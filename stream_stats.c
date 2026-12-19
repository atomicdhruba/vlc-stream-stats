/*****************************************************************************
 * stream_stats.c : Native VLC 3.0 OSD Stream Speed & Debug Stats Overlay
 *****************************************************************************
 * Copyright (C) 2026 Atomic Dhruba
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * This library is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 *
 * Renders a crisp, toggleable monospace "Stats for Nerds" overlay directly
 * inside VLC's Subpicture Unit (SPU) pipeline.
 *
 * Features:
 *   - Real-time download speed (delta bytes/sec + VLC input & demux bitrate)
 *   - Running average & peak speed + Unicode block throughput sparkline
 *   - Total data read, packets read, corrupted & discontinuity counts
 *   - Video codec, resolution, FPS, decoded/displayed/lost frames
 *   - Audio codec, sample rate, channels, played/lost audio buffers
 *   - Playback state, elapsed/duration (or LIVE), stream scheme & host
 *   - Instant keyboard shortcuts (configurable in VLC Preferences):
 *       F3 (alt: Ctrl+Alt+D) -> Toggle overlay ON / OFF
 *       Ctrl+F3              -> Cycle screen corner (TL / TR / BR / BL)
 *       Shift+F3             -> Toggle Full / Compact mode
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
# ifndef _WIN32_WINNT
#  define _WIN32_WINNT 0x0601
# endif
# include <winsock2.h>
# include <windows.h>
# ifndef poll
   static inline int poll( struct pollfd *fds, unsigned nfds, int timeout )
   {
       return WSAPoll( fds, nfds, timeout );
   }
# endif
#endif

#include <vlc_common.h>
#include <vlc_plugin.h>
#include <vlc_actions.h>
#include <vlc_filter.h>
#include <vlc_fourcc.h>
#include <vlc_input.h>
#include <vlc_input_item.h>
#include <vlc_playlist.h>
#include <vlc_subpicture.h>
#include <vlc_text_style.h>
#include <vlc_threads.h>
#include <vlc_variables.h>

#ifndef N_
# define N_(str) (str)
#endif

/*****************************************************************************
 * Configuration keys
 *****************************************************************************/
#define CFG_PREFIX "stream-stats-"

#define KEY_TOGGLE_DEFAULT "F3"
#define KEY_POS_DEFAULT    "Ctrl+F3"
#define KEY_MODE_DEFAULT   "Shift+F3"

static const int pi_pos_values[] = { 0, 1, 2, 3 };
static const char *const ppsz_pos_texts[] = {
    N_("Top-Left"),
    N_("Top-Right"),
    N_("Bottom-Right"),
    N_("Bottom-Left"),
};

/*****************************************************************************
 * Prototypes
 *****************************************************************************/
static int  Open( vlc_object_t * );
static void Close( vlc_object_t * );
static subpicture_t *SubSource( filter_t *, vlc_tick_t );

/*****************************************************************************
 * Module descriptor
 *****************************************************************************/
vlc_module_begin()
    set_shortname( N_("Stream Stats") )
    set_description( N_("Live stream speed and debug stats OSD overlay") )
    set_help( N_("Displays real-time network speed, bitrate, sparkline, packet "
                 "health, codec info, and frame drop statistics directly on "
                 "the video output. Toggle ON/OFF with F3 (or Ctrl+Alt+D).") )
    set_category( CAT_VIDEO )
    set_subcategory( SUBCAT_VIDEO_SUBPIC )
    set_capability( "sub source", 0 )
    add_shortcut( "stream_stats" )
    set_callbacks( Open, Close )

    set_section( N_("Shortcuts"), NULL )
    add_key( CFG_PREFIX "key", KEY_TOGGLE_DEFAULT,
             N_("Toggle overlay hotkey"),
             N_("Shortcut to toggle the Stream Stats overlay ON/OFF inside VLC."),
             false )
    add_key( CFG_PREFIX "alt-key", "Ctrl+Alt+d",
             N_("Secondary toggle hotkey"),
             N_("Optional backup shortcut to toggle the Stream Stats overlay ON/OFF."),
             false )
    add_key( CFG_PREFIX "pos-key", KEY_POS_DEFAULT,
             N_("Cycle corner hotkey"),
             N_("Shortcut to cycle the overlay corner (TL/TR/BR/BL)."),
             false )
    add_key( CFG_PREFIX "mode-key", KEY_MODE_DEFAULT,
             N_("Toggle compact mode hotkey"),
             N_("Shortcut to switch between Full and Compact stats modes."),
             false )

    set_section( N_("Display"), NULL )
    add_bool( CFG_PREFIX "visible", false,
              N_("Show overlay on startup"),
              N_("Start playback with the Stream Stats overlay already visible."),
              false )
    add_bool( CFG_PREFIX "compact", false,
              N_("Start in compact mode"),
              N_("Show a minimal 2-line stats strip instead of the full panel."),
              false )
    add_integer( CFG_PREFIX "position", 0,
                 N_("Overlay corner"),
                 N_("Corner of the video where the stats panel is anchored."),
                 false )
        change_integer_list( pi_pos_values, ppsz_pos_texts )
    add_integer_with_range( CFG_PREFIX "refresh", 500, 100, 5000,
                            N_("Refresh interval (ms)"),
                            N_("How often stats are sampled and redrawn."),
                            false )
    add_integer_with_range( CFG_PREFIX "margin", 18, 0, 200,
                            N_("Corner margin (px)"),
                            N_("Padding between the overlay and the video edges."),
                            false )
    add_integer_with_range( CFG_PREFIX "font-size", 0, 0, 64,
                            N_("Font size (px, 0 = auto)"),
                            N_("Fixed pixel font size, or 0 to auto-scale with video height."),
                            false )
    add_integer_with_range( CFG_PREFIX "rel-size", 19, 10, 60,
                            N_("Auto font scale (x0.1% height)"),
                            N_("Relative font size when Font size is 0 (19 = 1.9% of video height)."),
                            false )
    add_rgb( CFG_PREFIX "fg-color", 0xE6EDF3,
             N_("Text color"),
             N_("Foreground text color in 0xRRGGBB format."),
             false )
    add_rgb( CFG_PREFIX "bg-color", 0x0B0F17,
             N_("Background color"),
             N_("Panel background color in 0xRRGGBB format."),
             false )
    add_integer_with_range( CFG_PREFIX "bg-opacity", 224, 0, 255,
                            N_("Background opacity"),
                            N_("0 = fully transparent, 255 = fully opaque."),
                            false )
vlc_module_end()

/*****************************************************************************
 * Persistent cross-vout state (survives seeks, track changes, fullscreen)
 *****************************************************************************/
static vlc_mutex_t g_state_lock = VLC_STATIC_MUTEX;
static bool        g_b_initialized = false;
static bool        g_b_visible     = false;
static bool        g_b_compact     = false;
static int         g_i_position    = 0;
static uint64_t    g_u_generation  = 1;

/*****************************************************************************
 * Per-filter-instance context
 *****************************************************************************/
#define SPEED_HISTORY_LEN 20

typedef struct stats_snapshot_t
{
    bool     b_has_input;
    bool     b_has_stats;
    bool     b_is_net;
    int      i_state;
    int64_t  i_time_us;
    int64_t  i_length_us;
    uintptr_t u_item_id;

    /* input_stats_t */
    int64_t  i_read_packets;
    int64_t  i_read_bytes;
    float    f_input_bitrate;       /* MB/s (1e6 bytes/s) per VLC core */
    float    f_avg_input_bitrate;
    int64_t  i_demux_read_packets;
    int64_t  i_demux_read_bytes;
    float    f_demux_bitrate;
    float    f_avg_demux_bitrate;
    int64_t  i_demux_corrupted;
    int64_t  i_demux_discontinuity;
    int64_t  i_decoded_audio;
    int64_t  i_decoded_video;
    int64_t  i_displayed_pictures;
    int64_t  i_lost_pictures;
    int64_t  i_played_abuffers;
    int64_t  i_lost_abuffers;

    /* Video ES */
    bool     b_has_video;
    char     sz_vcodec[24];
    unsigned i_width;
    unsigned i_height;
    double   f_fps;
    unsigned i_vbitrate;

    /* Audio ES */
    bool     b_has_audio;
    char     sz_acodec[24];
    unsigned i_sample_rate;
    unsigned i_channels;
    unsigned i_abitrate;

    /* Source URI summary */
    char     sz_scheme[16];
    char     sz_host[64];
} stats_snapshot_t;

struct filter_sys_t
{
    vlc_mutex_t    lock;

    uint_fast32_t  i_toggle_key;
    uint_fast32_t  i_alt_toggle_key;
    uint_fast32_t  i_pos_key;
    uint_fast32_t  i_mode_key;
    char           sz_toggle_label[32];
    char           sz_alt_toggle_label[32];
    char           sz_pos_label[32];
    char           sz_mode_label[32];

    vlc_tick_t     i_refresh_us;
    int            i_margin;
    int            i_font_size;
    float          f_rel_size;
    int            i_fg_color;
    int            i_bg_color;
    uint8_t        i_bg_opacity;

    /* Redraw / toggle tracking */
    uint64_t       u_last_gen;
    vlc_tick_t     i_last_update_us;
    bool           b_cleared_once;

    /* Rate & sparkline tracking */
    uintptr_t      u_last_item_id;
    vlc_tick_t     i_start_sample_us;
    int64_t        i_start_read_bytes;
    vlc_tick_t     i_last_sample_us;
    int64_t        i_last_read_bytes;
    double         f_cur_mbps;
    double         f_avg_mbps;
    double         f_peak_mbps;
    double         pf_history[SPEED_HISTORY_LEN];
    int            i_hist_pos;
    int            i_hist_count;
};

/*****************************************************************************
 * Key helpers
 *****************************************************************************/
static uint_fast32_t NormalizeKey( uint_fast32_t i_key )
{
    uint_fast32_t i_mod  = i_key & KEY_MODIFIER;
    uint_fast32_t i_code = i_key & ~KEY_MODIFIER;
    if( i_code >= 'A' && i_code <= 'Z' )
        i_code = (uint_fast32_t)( i_code + ( 'a' - 'A' ) );
    return i_mod | i_code;
}

static void FormatPrettyKey( const char *psz_in, char *psz_out, size_t i_sz )
{
    snprintf( psz_out, i_sz, "%s", psz_in );
    size_t n = strlen( psz_out );
    /* Uppercase single trailing letter (e.g. Ctrl+Alt+d -> Ctrl+Alt+D) */
    if( n >= 2 && ( psz_out[n - 2] == '+' || psz_out[n - 2] == '-' ) &&
        psz_out[n - 1] >= 'a' && psz_out[n - 1] <= 'z' )
    {
        psz_out[n - 1] = (char)( psz_out[n - 1] - ( 'a' - 'A' ) );
    }
}

static uint_fast32_t LoadHotkey( filter_t *p_filter, const char *psz_var,
                                 const char *psz_fallback, char *psz_label,
                                 size_t i_label_sz )
{
    char *psz_cfg = var_InheritString( p_filter, psz_var );
    const char *psz_use = ( psz_cfg && psz_cfg[0] != '\0' ) ? psz_cfg : psz_fallback;

    uint_fast32_t i_key = NormalizeKey( vlc_str2keycode( psz_use ) );
    if( i_key == KEY_UNSET && psz_fallback && psz_fallback[0] != '\0' )
        i_key = NormalizeKey( vlc_str2keycode( psz_fallback ) );

    char *psz_pretty = ( i_key != KEY_UNSET ) ? vlc_keycode2str( i_key, false ) : NULL;
    if( psz_pretty && psz_pretty[0] != '\0' )
        FormatPrettyKey( psz_pretty, psz_label, i_label_sz );
    else
        FormatPrettyKey( psz_use, psz_label, i_label_sz );

    free( psz_pretty );
    free( psz_cfg );
    return i_key;
}

static int KeyCallback( vlc_object_t *p_this, char const *psz_var,
                        vlc_value_t oldval, vlc_value_t newval, void *p_data )
{
    VLC_UNUSED( p_this );
    VLC_UNUSED( psz_var );
    VLC_UNUSED( oldval );

    filter_t *p_filter = (filter_t *)p_data;
    filter_sys_t *p_sys = p_filter->p_sys;
    uint_fast32_t i_pressed = NormalizeKey( (uint_fast32_t)newval.i_int );

    if( i_pressed == KEY_UNSET )
        return VLC_SUCCESS;

    if( ( p_sys->i_toggle_key != KEY_UNSET && i_pressed == p_sys->i_toggle_key ) ||
        ( p_sys->i_alt_toggle_key != KEY_UNSET && i_pressed == p_sys->i_alt_toggle_key ) )
    {
        vlc_mutex_lock( &g_state_lock );
        g_b_visible = !g_b_visible;
        g_u_generation++;
        vlc_mutex_unlock( &g_state_lock );
    }
    else if( p_sys->i_pos_key != KEY_UNSET && i_pressed == p_sys->i_pos_key )
    {
        vlc_mutex_lock( &g_state_lock );
        g_i_position = ( g_i_position + 1 ) % 4;
        g_u_generation++;
        vlc_mutex_unlock( &g_state_lock );
    }
    else if( p_sys->i_mode_key != KEY_UNSET && i_pressed == p_sys->i_mode_key )
    {
        vlc_mutex_lock( &g_state_lock );
        g_b_compact = !g_b_compact;
        g_u_generation++;
        vlc_mutex_unlock( &g_state_lock );
    }

    return VLC_SUCCESS;
}

/*****************************************************************************
 * Formatting helpers
 *****************************************************************************/
static void FormatBytes( int64_t i_bytes, char *psz_out, size_t i_sz )
{
    if( i_bytes < 0 )
        i_bytes = 0;
    double d = (double)i_bytes;
    if( d >= 1073741824.0 )
        snprintf( psz_out, i_sz, "%.2f GB", d / 1073741824.0 );
    else if( d >= 1048576.0 )
        snprintf( psz_out, i_sz, "%.2f MB", d / 1048576.0 );
    else if( d >= 1024.0 )
        snprintf( psz_out, i_sz, "%.1f KB", d / 1024.0 );
    else
        snprintf( psz_out, i_sz, "%" PRId64 " B", i_bytes );
}

static void FormatRate( double f_mbps, char *psz_out, size_t i_sz )
{
    if( f_mbps < 0.0 || !isfinite( f_mbps ) )
        f_mbps = 0.0;
    if( f_mbps >= 1.0 )
        snprintf( psz_out, i_sz, "%.2f Mbps (%.2f MB/s)", f_mbps, f_mbps / 8.0 );
    else
        snprintf( psz_out, i_sz, "%.0f kbps (%.1f KB/s)", f_mbps * 1000.0, f_mbps * 125.0 );
}

static void FormatShortMbps( double f_mbps, char *psz_out, size_t i_sz )
{
    if( f_mbps < 0.0 || !isfinite( f_mbps ) )
        f_mbps = 0.0;
    if( f_mbps >= 1.0 )
        snprintf( psz_out, i_sz, "%.2f Mbps", f_mbps );
    else
        snprintf( psz_out, i_sz, "%.0f kbps", f_mbps * 1000.0 );
}

static void FormatDuration( int64_t i_us, char *psz_out, size_t i_sz )
{
    if( i_us < 0 )
        i_us = 0;
    int64_t i_sec = i_us / CLOCK_FREQ;
    int64_t i_h = i_sec / 3600;
    int64_t i_m = ( i_sec % 3600 ) / 60;
    int64_t i_s = i_sec % 60;
    if( i_h > 0 )
        snprintf( psz_out, i_sz, "%" PRId64 ":%02" PRId64 ":%02" PRId64, i_h, i_m, i_s );
    else
        snprintf( psz_out, i_sz, "%02" PRId64 ":%02" PRId64, i_m, i_s );
}

static const char *StateLabel( int i_state )
{
    switch( i_state )
    {
        case INIT_S:    return "INIT";
        case OPENING_S: return "OPEN";
        case PLAYING_S: return "PLAY";
        case PAUSE_S:   return "PAUSE";
        case END_S:     return "END";
        case ERROR_S:   return "ERR";
        default:        return "?";
    }
}

static void CopyFourccName( int i_cat, vlc_fourcc_t i_codec,
                            char *psz_out, size_t i_sz )
{
    if( i_codec == 0 )
    {
        snprintf( psz_out, i_sz, "n/a" );
        return;
    }

    /* Clean short codec names for crisp HUD display */
    switch( i_codec )
    {
        case VLC_CODEC_H264:  snprintf( psz_out, i_sz, "H264" ); return;
        case VLC_CODEC_HEVC:  snprintf( psz_out, i_sz, "HEVC" ); return;
        case VLC_CODEC_AV1:   snprintf( psz_out, i_sz, "AV1" );  return;
        case VLC_CODEC_VP9:   snprintf( psz_out, i_sz, "VP9" );  return;
        case VLC_CODEC_VP8:   snprintf( psz_out, i_sz, "VP8" );  return;
        case VLC_CODEC_MP4V:  snprintf( psz_out, i_sz, "MP4V" ); return;
        case VLC_CODEC_MPGV:  snprintf( psz_out, i_sz, "MPEG2" ); return;
        case VLC_CODEC_MP4A:  snprintf( psz_out, i_sz, "AAC" );  return;
        case VLC_CODEC_OPUS:  snprintf( psz_out, i_sz, "OPUS" ); return;
        case VLC_CODEC_VORBIS:snprintf( psz_out, i_sz, "VORB" ); return;
        case VLC_CODEC_MP3:   snprintf( psz_out, i_sz, "MP3" );  return;
        case VLC_CODEC_A52:   snprintf( psz_out, i_sz, "AC3" );  return;
        case VLC_CODEC_EAC3:  snprintf( psz_out, i_sz, "EAC3" ); return;
        case VLC_CODEC_FLAC:  snprintf( psz_out, i_sz, "FLAC" ); return;
        default: break;
    }

    /* Fallback: 4-char uppercase FourCC (compact & readable) */
    char sz_fcc[5];
    vlc_fourcc_to_char( i_codec, sz_fcc );
    sz_fcc[4] = '\0';
    bool b_printable = true;
    for( int i = 0; i < 4; i++ )
    {
        if( sz_fcc[i] < 32 || sz_fcc[i] > 126 )
        {
            b_printable = false;
            break;
        }
        if( sz_fcc[i] >= 'a' && sz_fcc[i] <= 'z' )
            sz_fcc[i] = (char)( sz_fcc[i] - ( 'a' - 'A' ) );
    }
    while( b_printable && sz_fcc[0] != '\0' )
    {
        size_t n = strlen( sz_fcc );
        if( n > 0 && sz_fcc[n - 1] == ' ' )
            sz_fcc[n - 1] = '\0';
        else
            break;
    }
    if( b_printable && sz_fcc[0] != '\0' )
    {
        snprintf( psz_out, i_sz, "%s", sz_fcc );
        return;
    }

    const char *psz_desc = vlc_fourcc_GetDescription( i_cat, i_codec );
    if( psz_desc && psz_desc[0] != '\0' )
        snprintf( psz_out, i_sz, "%.10s", psz_desc );
    else
        snprintf( psz_out, i_sz, "n/a" );
}

static void ParseUriSummary( const char *psz_uri,
                             char *psz_scheme, size_t i_scheme_sz,
                             char *psz_host, size_t i_host_sz,
                             bool *pb_is_net )
{
    psz_scheme[0] = '\0';
    psz_host[0] = '\0';

    if( !psz_uri || psz_uri[0] == '\0' )
    {
        snprintf( psz_scheme, i_scheme_sz, "NONE" );
        snprintf( psz_host, i_host_sz, "-" );
        return;
    }

    const char *p_sep = strstr( psz_uri, "://" );
    if( !p_sep )
    {
        snprintf( psz_scheme, i_scheme_sz, "LOCAL" );
        snprintf( psz_host, i_host_sz, "local" );
        return;
    }

    size_t i_len = (size_t)( p_sep - psz_uri );
    if( i_len >= i_scheme_sz )
        i_len = i_scheme_sz - 1;
    for( size_t i = 0; i < i_len; i++ )
    {
        char c = psz_uri[i];
        if( c >= 'a' && c <= 'z' )
            c = (char)( c - ( 'a' - 'A' ) );
        psz_scheme[i] = c;
    }
    psz_scheme[i_len] = '\0';

    if( strcmp( psz_scheme, "FILE" ) == 0 )
    {
        const char *p_slash = strrchr( psz_uri, '/' );
        const char *p_base = p_slash ? p_slash + 1 : p_sep + 3;
        snprintf( psz_host, i_host_sz, "%s", p_base );
        return;
    }

    *pb_is_net = true;
    const char *p_start = p_sep + 3;
    /* Skip optional user:pass@ */
    const char *p_at = strchr( p_start, '@' );
    const char *p_slash = strchr( p_start, '/' );
    if( p_at && ( !p_slash || p_at < p_slash ) )
        p_start = p_at + 1;

    const char *p_end = p_start;
    while( *p_end != '\0' && *p_end != '/' && *p_end != '?' && *p_end != '#' )
        p_end++;

    size_t i_hlen = (size_t)( p_end - p_start );
    if( i_hlen == 0 )
    {
        snprintf( psz_host, i_host_sz, "-" );
    }
    else if( i_hlen < i_host_sz )
    {
        memcpy( psz_host, p_start, i_hlen );
        psz_host[i_hlen] = '\0';
    }
    else
    {
        memcpy( psz_host, p_start, i_host_sz - 4 );
        memcpy( psz_host + i_host_sz - 4, "...", 4 );
    }
}

/* Build UTF-8 Unicode block sparkline (Consolas supports U+2581..U+2588). */
static void BuildSparkline( const filter_sys_t *p_sys,
                            char *psz_out, size_t i_sz )
{
    static const char *const ppsz_bars[] = {
        "\xe2\x96\x81", /* ▁ */
        "\xe2\x96\x82", /* ▂ */
        "\xe2\x96\x83", /* ▃ */
        "\xe2\x96\x84", /* ▄ */
        "\xe2\x96\x85", /* ▅ */
        "\xe2\x96\x86", /* ▆ */
        "\xe2\x96\x87", /* ▇ */
        "\xe2\x96\x88", /* █ */
    };
    const int i_nlevels = (int)( sizeof( ppsz_bars ) / sizeof( ppsz_bars[0] ) );

    if( i_sz < (size_t)( SPEED_HISTORY_LEN * 3 + 1 ) )
    {
        psz_out[0] = '\0';
        return;
    }

    double f_max = 0.0;
    for( int i = 0; i < p_sys->i_hist_count; i++ )
    {
        if( p_sys->pf_history[i] > f_max )
            f_max = p_sys->pf_history[i];
    }
    if( f_max < 0.05 )
        f_max = 0.05;

    size_t i_pos = 0;
    int i_pad = SPEED_HISTORY_LEN - p_sys->i_hist_count;
    for( int i = 0; i < i_pad; i++ )
    {
        memcpy( psz_out + i_pos, ppsz_bars[0], 3 );
        i_pos += 3;
    }

    int i_start = ( p_sys->i_hist_count < SPEED_HISTORY_LEN )
                    ? 0
                    : p_sys->i_hist_pos;
    for( int i = 0; i < p_sys->i_hist_count; i++ )
    {
        double v = p_sys->pf_history[( i_start + i ) % SPEED_HISTORY_LEN];
        int i_idx = (int)( ( v / f_max ) * (double)( i_nlevels - 1 ) + 0.5 );
        if( i_idx < 0 )
            i_idx = 0;
        if( i_idx >= i_nlevels )
            i_idx = i_nlevels - 1;
        memcpy( psz_out + i_pos, ppsz_bars[i_idx], 3 );
        i_pos += 3;
    }
    psz_out[i_pos] = '\0';
}

static size_t Utf8CharLen( const char *psz_s )
{
    size_t n = 0;
    for( const unsigned char *p = (const unsigned char *)psz_s; *p != 0; p++ )
    {
        if( ( *p & 0xC0 ) != 0x80 )
            n++;
    }
    return n;
}

static void TruncateAscii( char *psz_out, size_t i_sz, const char *psz_in, size_t i_max )
{
    size_t i_len = strlen( psz_in );
    if( i_len <= i_max )
    {
        snprintf( psz_out, i_sz, "%s", psz_in );
        return;
    }
    if( i_max >= 4 && i_max < i_sz )
    {
        memcpy( psz_out, psz_in, i_max - 3 );
        memcpy( psz_out + i_max - 3, "...", 4 );
    }
    else
    {
        snprintf( psz_out, i_sz, "%.*s", (int)( i_sz > 1 ? i_sz - 1 : 0 ), psz_in );
    }
}

/*****************************************************************************
 * Styled text-segment builder (multi-color monospace dark card)
 *****************************************************************************/
#define HUD_COL_TITLE   0x58A6FF   /* crisp accent blue */
#define HUD_COL_GREEN   0x3FB950   /* healthy / play / live speed */
#define HUD_COL_AMBER   0xD29922   /* warning / pause / mild drops */
#define HUD_COL_RED     0xF85149   /* error / heavy drops */
#define HUD_COL_LABEL   0x8B949E   /* muted label */
#define HUD_COL_MUTED   0x6E7681   /* footer / divider */
#define HUD_COL_BORDER  0x3B4352   /* subtle card border */

typedef struct hud_style_cfg_t
{
    int     i_fg_color;
    int     i_bg_color;
    uint8_t i_bg_opacity;
    int     i_font_px;
} hud_style_cfg_t;

typedef struct hud_builder_t
{
    text_segment_t *p_head;
    text_segment_t *p_tail;
    int             i_box_cols;
    int             i_rows;
    hud_style_cfg_t cfg;
} hud_builder_t;

static void RgbToYuv( uint32_t i_rgb, uint8_t *p_y, uint8_t *p_u, uint8_t *p_v )
{
    int r = (int)( ( i_rgb >> 16 ) & 0xFF );
    int g = (int)( ( i_rgb >>  8 ) & 0xFF );
    int b = (int)(   i_rgb         & 0xFF );
    int y = ( (  66 * r + 129 * g +  25 * b + 128 ) >> 8 ) +  16;
    int u = ( ( -38 * r -  74 * g + 112 * b + 128 ) >> 8 ) + 128;
    int v = ( ( 112 * r -  94 * g -  18 * b + 128 ) >> 8 ) + 128;
    *p_y = (uint8_t)( y < 0 ? 0 : ( y > 255 ? 255 : y ) );
    *p_u = (uint8_t)( u < 0 ? 0 : ( u > 255 ? 255 : u ) );
    *p_v = (uint8_t)( v < 0 ? 0 : ( v > 255 ? 255 : v ) );
}

/* Render an anti-aliased rounded glass card with 1px border & top accent line. */
static subpicture_region_t *CreateCardRegion( int i_w, int i_h, int i_radius,
                                              uint32_t i_bg_rgb, uint8_t i_bg_alpha,
                                              uint32_t i_border_rgb, uint8_t i_border_alpha,
                                              uint32_t i_accent_rgb, int i_accent_h )
{
    if( i_w < 8 || i_h < 8 )
        return NULL;

    video_format_t fmt;
    video_format_Init( &fmt, VLC_CODEC_YUVA );
    fmt.i_width          = (unsigned)i_w;
    fmt.i_height         = (unsigned)i_h;
    fmt.i_visible_width  = (unsigned)i_w;
    fmt.i_visible_height = (unsigned)i_h;
    fmt.i_sar_num        = 1;
    fmt.i_sar_den        = 1;

    subpicture_region_t *p_bg = subpicture_region_New( &fmt );
    if( !p_bg || !p_bg->p_picture )
    {
        if( p_bg )
            subpicture_region_Delete( p_bg );
        return NULL;
    }

    uint8_t bg_y, bg_u, bg_v;
    uint8_t bd_y, bd_u, bd_v;
    uint8_t ac_y, ac_u, ac_v;
    RgbToYuv( i_bg_rgb, &bg_y, &bg_u, &bg_v );
    RgbToYuv( i_border_rgb, &bd_y, &bd_u, &bd_v );
    RgbToYuv( i_accent_rgb, &ac_y, &ac_u, &ac_v );

    picture_t *p_pic = p_bg->p_picture;
    float f_hw = (float)i_w * 0.5f;
    float f_hh = (float)i_h * 0.5f;
    float f_r  = (float)i_radius;
    if( f_r > f_hh - 1.0f )
        f_r = f_hh - 1.0f;
    if( f_r < 2.0f )
        f_r = 2.0f;

    float f_bg_a = (float)i_bg_alpha / 255.0f;
    float f_bd_a = (float)i_border_alpha / 255.0f;
    float f_ac_a = ( f_bg_a > 0.85f ? 0.95f : f_bg_a + 0.1f );
    if( f_ac_a > 1.0f )
        f_ac_a = 1.0f;

    for( int y = 0; y < i_h; y++ )
    {
        uint8_t *row_y = p_pic->p[0].p_pixels + y * p_pic->p[0].i_pitch;
        uint8_t *row_u = p_pic->p[1].p_pixels + y * p_pic->p[1].i_pitch;
        uint8_t *row_v = p_pic->p[2].p_pixels + y * p_pic->p[2].i_pitch;
        uint8_t *row_a = p_pic->p[3].p_pixels + y * p_pic->p[3].i_pitch;

        float py = fabsf( ( (float)y + 0.5f ) - f_hh ) - ( f_hh - f_r );
        float qy = py > 0.0f ? py : 0.0f;

        for( int x = 0; x < i_w; x++ )
        {
            float px = fabsf( ( (float)x + 0.5f ) - f_hw ) - ( f_hw - f_r );
            float qx = px > 0.0f ? px : 0.0f;
            float inside = fminf( fmaxf( px, py ), 0.0f );
            float sdf = sqrtf( qx * qx + qy * qy ) + inside - f_r;

            /* Outer rounded mask coverage [0..1] */
            float cov = 0.5f - sdf;
            if( cov <= 0.0f )
            {
                row_y[x] = 0; row_u[x] = 128; row_v[x] = 128; row_a[x] = 0;
                continue;
            }
            if( cov > 1.0f )
                cov = 1.0f;

            /* 1px border ring near outer edge (-1.25 .. 0) */
            float bd_mix = 0.0f;
            if( sdf > -1.4f )
            {
                bd_mix = 1.0f - fabsf( sdf + 0.55f ) / 0.85f;
                if( bd_mix < 0.0f )
                    bd_mix = 0.0f;
                if( bd_mix > 1.0f )
                    bd_mix = 1.0f;
            }

            /* Subtle top accent bar clipped by rounded card mask */
            float cy = bg_y, cu = bg_u, cv = bg_v;
            float base_a = f_bg_a;
            if( y < i_accent_h )
            {
                cy = ac_y; cu = ac_u; cv = ac_v;
                base_a = f_ac_a;
            }
            else if( bd_mix > 0.0f )
            {
                cy = cy * ( 1.0f - bd_mix ) + (float)bd_y * bd_mix;
                cu = cu * ( 1.0f - bd_mix ) + (float)bd_u * bd_mix;
                cv = cv * ( 1.0f - bd_mix ) + (float)bd_v * bd_mix;
                base_a = base_a * ( 1.0f - bd_mix ) + f_bd_a * bd_mix;
            }

            float final_a = base_a * cov;
            row_y[x] = (uint8_t)( cy < 0.0f ? 0 : ( cy > 255.0f ? 255 : cy ) );
            row_u[x] = (uint8_t)( cu < 0.0f ? 0 : ( cu > 255.0f ? 255 : cu ) );
            row_v[x] = (uint8_t)( cv < 0.0f ? 0 : ( cv > 255.0f ? 255 : cv ) );
            row_a[x] = (uint8_t)( final_a * 255.0f + 0.5f );
        }
    }

    p_bg->i_alpha      = 255;
    p_bg->b_noregionbg = false;
    return p_bg;
}

/* Text segments sit transparently over the YUVA rounded glass card. */
static void HudAppendSeg( hud_builder_t *p_b, const char *psz_text,
                          int i_color, bool b_bold )
{
    if( !psz_text || psz_text[0] == '\0' )
        return;

    text_segment_t *p_seg = text_segment_New( psz_text );
    if( !p_seg )
        return;

    text_style_t *p_style = text_style_Create( STYLE_NO_DEFAULTS );
    if( p_style )
    {
        p_style->i_features = STYLE_HAS_FONT_COLOR |
                              STYLE_HAS_FONT_ALPHA |
                              STYLE_HAS_FLAGS |
                              STYLE_HAS_BACKGROUND_ALPHA |
                              STYLE_HAS_OUTLINE_ALPHA |
                              STYLE_HAS_SHADOW_ALPHA |
                              STYLE_HAS_WRAP_INFO;
        p_style->i_style_flags      = STYLE_MONOSPACED | ( b_bold ? STYLE_BOLD : 0 );
        p_style->e_wrapinfo         = STYLE_WRAP_NONE;
        p_style->psz_monofontname   = strdup( "Consolas" );
        p_style->i_font_color       = i_color & 0xFFFFFF;
        p_style->i_font_alpha       = STYLE_ALPHA_OPAQUE;
        p_style->i_background_alpha = STYLE_ALPHA_TRANSPARENT;
        p_style->i_outline_alpha    = STYLE_ALPHA_TRANSPARENT;
        p_style->i_shadow_alpha     = STYLE_ALPHA_TRANSPARENT;
        p_style->i_font_size        = p_b->cfg.i_font_px;
        p_style->f_font_relsize     = 0.0f;
        p_seg->style = p_style;
    }

    if( !p_b->p_head )
        p_b->p_head = p_seg;
    else
        p_b->p_tail->p_next = p_seg;
    p_b->p_tail = p_seg;
}

static void HudNewline( hud_builder_t *p_b )
{
    HudAppendSeg( p_b, "\n", p_b->cfg.i_fg_color, false );
    p_b->i_rows++;
}

static void HudDividerRow( hud_builder_t *p_b )
{
    char sz_div[256];
    int i_inner = p_b->i_box_cols;
    if( i_inner < 8 )
        i_inner = 8;
    if( i_inner > 64 )
        i_inner = 64;
    size_t i_pos = 0;
    for( int i = 0; i < i_inner; i++ )
    {
        memcpy( sz_div + i_pos, "\xe2\x94\x80", 3 ); /* ─ */
        i_pos += 3;
    }
    sz_div[i_pos] = '\0';
    HudAppendSeg( p_b, sz_div, HUD_COL_BORDER, false );
    HudNewline( p_b );
}

static void HudKVRow( hud_builder_t *p_b, const char *psz_key,
                      const char *psz_val, int i_val_color, bool b_val_bold )
{
    char sz_left[24];
    snprintf( sz_left, sizeof( sz_left ), "%-8s ", psz_key );
    HudAppendSeg( p_b, sz_left, HUD_COL_LABEL, false );
    HudAppendSeg( p_b, psz_val, i_val_color, b_val_bold );
    HudNewline( p_b );
}

/*****************************************************************************
 * Safe race-free input lookup via libvlc children -> playlist
 *****************************************************************************/
static input_thread_t *GetCurrentInputSafe( filter_t *p_filter )
{
    if( !p_filter->obj.libvlc )
        return NULL;

    vlc_list_t *p_children = vlc_list_children( VLC_OBJECT( p_filter->obj.libvlc ) );
    if( !p_children )
        return NULL;

    playlist_t *p_playlist = NULL;
    input_thread_t *p_input = NULL;

    for( int i = 0; i < p_children->i_count; i++ )
    {
        vlc_object_t *p_child = (vlc_object_t *)p_children->p_values[i].p_address;
        if( !p_child )
            continue;
        if( !p_playlist && p_child->obj.object_type &&
            strcmp( p_child->obj.object_type, "playlist" ) == 0 )
        {
            p_playlist = (playlist_t *)p_child;
        }
    }

    if( p_playlist )
        p_input = playlist_CurrentInput( p_playlist );

    /* vlc_list_release() releases every child object held by vlc_list_children(). */
    vlc_list_release( p_children );

    return p_input;
}

static void ReadSnapshot( filter_t *p_filter, stats_snapshot_t *p_snap )
{
    memset( p_snap, 0, sizeof( *p_snap ) );

    input_thread_t *p_input = GetCurrentInputSafe( p_filter );
    if( !p_input )
        return;

    p_snap->b_has_input = true;
    p_snap->i_state = (int)input_GetState( p_input );
    input_Control( p_input, INPUT_GET_TIME, &p_snap->i_time_us );
    if( input_Control( p_input, INPUT_GET_LENGTH, &p_snap->i_length_us ) != VLC_SUCCESS )
        p_snap->i_length_us = 0;

    input_item_t *p_item = input_GetItem( p_input );
    if( p_item )
    {
        input_item_Hold( p_item );
        p_snap->u_item_id = (uintptr_t)p_item;

        vlc_mutex_lock( &p_item->lock );

        p_snap->b_is_net = p_item->b_net || ( p_item->i_type == ITEM_TYPE_STREAM );
        ParseUriSummary( p_item->psz_uri,
                         p_snap->sz_scheme, sizeof( p_snap->sz_scheme ),
                         p_snap->sz_host, sizeof( p_snap->sz_host ),
                         &p_snap->b_is_net );

        for( int i = 0; i < p_item->i_es; i++ )
        {
            const es_format_t *p_es = p_item->es[i];
            if( !p_es )
                continue;
            if( p_es->i_cat == VIDEO_ES && !p_snap->b_has_video )
            {
                p_snap->b_has_video = true;
                vlc_fourcc_t i_fcc = p_es->i_codec
                                     ? p_es->i_codec
                                     : p_es->i_original_fourcc;
                CopyFourccName( VIDEO_ES, i_fcc,
                                p_snap->sz_vcodec, sizeof( p_snap->sz_vcodec ) );
                p_snap->i_width = p_es->video.i_visible_width
                                  ? p_es->video.i_visible_width
                                  : p_es->video.i_width;
                p_snap->i_height = p_es->video.i_visible_height
                                   ? p_es->video.i_visible_height
                                   : p_es->video.i_height;
                if( p_es->video.i_frame_rate > 0 && p_es->video.i_frame_rate_base > 0 )
                    p_snap->f_fps = (double)p_es->video.i_frame_rate /
                                    (double)p_es->video.i_frame_rate_base;
                p_snap->i_vbitrate = p_es->i_bitrate;
            }
            else if( p_es->i_cat == AUDIO_ES && !p_snap->b_has_audio )
            {
                p_snap->b_has_audio = true;
                vlc_fourcc_t i_fcc = p_es->i_codec
                                     ? p_es->i_codec
                                     : p_es->i_original_fourcc;
                CopyFourccName( AUDIO_ES, i_fcc,
                                p_snap->sz_acodec, sizeof( p_snap->sz_acodec ) );
                p_snap->i_sample_rate = p_es->audio.i_rate;
                p_snap->i_channels = p_es->audio.i_channels;
                p_snap->i_abitrate = p_es->i_bitrate;
            }
        }

        input_stats_t *p_stats = p_item->p_stats;
        if( p_stats )
        {
            vlc_mutex_lock( &p_stats->lock );
            p_snap->b_has_stats           = true;
            p_snap->i_read_packets        = p_stats->i_read_packets;
            p_snap->i_read_bytes          = p_stats->i_read_bytes;
            p_snap->f_input_bitrate       = p_stats->f_input_bitrate;
            p_snap->f_avg_input_bitrate   = p_stats->f_average_input_bitrate;
            p_snap->i_demux_read_packets  = p_stats->i_demux_read_packets;
            p_snap->i_demux_read_bytes    = p_stats->i_demux_read_bytes;
            p_snap->f_demux_bitrate       = p_stats->f_demux_bitrate;
            p_snap->f_avg_demux_bitrate   = p_stats->f_average_demux_bitrate;
            p_snap->i_demux_corrupted     = p_stats->i_demux_corrupted;
            p_snap->i_demux_discontinuity = p_stats->i_demux_discontinuity;
            p_snap->i_decoded_audio       = p_stats->i_decoded_audio;
            p_snap->i_decoded_video       = p_stats->i_decoded_video;
            p_snap->i_displayed_pictures  = p_stats->i_displayed_pictures;
            p_snap->i_lost_pictures       = p_stats->i_lost_pictures;
            p_snap->i_played_abuffers     = p_stats->i_played_abuffers;
            p_snap->i_lost_abuffers       = p_stats->i_lost_abuffers;
            vlc_mutex_unlock( &p_stats->lock );
        }

        vlc_mutex_unlock( &p_item->lock );
        input_item_Release( p_item );
    }

    vlc_object_release( p_input );
}

static void UpdateSpeedTracking( filter_sys_t *p_sys,
                                 const stats_snapshot_t *p_snap,
                                 vlc_tick_t i_now_us )
{
    if( !p_snap->b_has_stats )
        return;

    /* Reset counters when switching media items or after a counter reset */
    if( p_snap->u_item_id != p_sys->u_last_item_id ||
        p_snap->i_read_bytes < p_sys->i_last_read_bytes )
    {
        p_sys->u_last_item_id    = p_snap->u_item_id;
        p_sys->i_start_sample_us = i_now_us;
        p_sys->i_start_read_bytes = p_snap->i_read_bytes;
        p_sys->i_last_sample_us  = i_now_us;
        p_sys->i_last_read_bytes = p_snap->i_read_bytes;
        p_sys->f_cur_mbps        = (double)p_snap->f_input_bitrate * 8.0;
        p_sys->f_avg_mbps        = (double)p_snap->f_avg_input_bitrate * 8.0;
        p_sys->f_peak_mbps       = p_sys->f_cur_mbps;
        p_sys->i_hist_pos        = 0;
        p_sys->i_hist_count      = 0;
        memset( p_sys->pf_history, 0, sizeof( p_sys->pf_history ) );
        return;
    }

    vlc_tick_t i_dt = i_now_us - p_sys->i_last_sample_us;
    if( i_dt >= 100000 ) /* >= 100 ms */
    {
        int64_t i_dbytes = p_snap->i_read_bytes - p_sys->i_last_read_bytes;
        double f_delta_mbps = ( (double)i_dbytes * 8.0 ) / (double)i_dt;
        double f_vlc_in_mbps = (double)p_snap->f_input_bitrate * 8.0;
        double f_vlc_avg_mbps = (double)p_snap->f_avg_input_bitrate * 8.0;
        if( f_delta_mbps < 0.0 || !isfinite( f_delta_mbps ) )
            f_delta_mbps = 0.0;

        p_sys->f_cur_mbps = f_delta_mbps;
        p_sys->i_last_sample_us = i_now_us;
        p_sys->i_last_read_bytes = p_snap->i_read_bytes;

        vlc_tick_t i_total_dt = i_now_us - p_sys->i_start_sample_us;
        int64_t i_total_dbytes = p_snap->i_read_bytes - p_sys->i_start_read_bytes;
        if( i_total_dt >= 500000 && i_total_dbytes > 0 )
            p_sys->f_avg_mbps = ( (double)i_total_dbytes * 8.0 ) / (double)i_total_dt;
        else if( f_vlc_avg_mbps > 0.0 && isfinite( f_vlc_avg_mbps ) )
            p_sys->f_avg_mbps = f_vlc_avg_mbps;
        else
            p_sys->f_avg_mbps = p_sys->f_cur_mbps;

        if( p_sys->f_cur_mbps > p_sys->f_peak_mbps )
            p_sys->f_peak_mbps = p_sys->f_cur_mbps;
        if( f_vlc_in_mbps > p_sys->f_peak_mbps && isfinite( f_vlc_in_mbps ) )
            p_sys->f_peak_mbps = f_vlc_in_mbps;

        p_sys->pf_history[p_sys->i_hist_pos] = p_sys->f_cur_mbps;
        p_sys->i_hist_pos = ( p_sys->i_hist_pos + 1 ) % SPEED_HISTORY_LEN;
        if( p_sys->i_hist_count < SPEED_HISTORY_LEN )
            p_sys->i_hist_count++;
    }
}

static int StateColor( int i_state )
{
    switch( i_state )
    {
        case PLAYING_S: return HUD_COL_GREEN;
        case PAUSE_S:
        case OPENING_S:
        case INIT_S:    return HUD_COL_AMBER;
        case ERROR_S:   return HUD_COL_RED;
        default:        return HUD_COL_LABEL;
    }
}

static text_segment_t *BuildHudSegments( const filter_sys_t *p_sys,
                                         const stats_snapshot_t *p_snap,
                                         bool b_compact,
                                         const hud_style_cfg_t *p_cfg,
                                         int *pi_out_cols,
                                         int *pi_out_rows )
{
    hud_builder_t b;
    memset( &b, 0, sizeof( b ) );
    b.cfg = *p_cfg;
    b.i_box_cols = b_compact ? 50 : 46;

    if( !p_snap->b_has_input || !p_snap->b_has_stats )
    {
        b.i_box_cols = 26;
        HudAppendSeg( &b, "STREAM STATS", HUD_COL_TITLE, true );
        HudNewline( &b );
        HudAppendSeg( &b, "Waiting for media...", HUD_COL_LABEL, false );
        HudNewline( &b );
        char sz_hint[64];
        snprintf( sz_hint, sizeof( sz_hint ), "%s to hide", p_sys->sz_toggle_label );
        HudAppendSeg( &b, sz_hint, HUD_COL_MUTED, false );
        *pi_out_cols = b.i_box_cols;
        *pi_out_rows = b.i_rows + 1;
        return b.p_head;
    }

    char sz_net_rate[48], sz_short_cur[24], sz_vlc_in[24], sz_avg[24], sz_peak[24];
    char sz_dmx[24], sz_total[24], sz_cur_t[24], sz_len_t[24];
    char sz_spark[SPEED_HISTORY_LEN * 3 + 1];

    double f_vlc_in_mbps = (double)p_snap->f_input_bitrate * 8.0;
    double f_dmx_mbps    = (double)p_snap->f_demux_bitrate * 8.0;

    FormatRate( p_sys->f_cur_mbps, sz_net_rate, sizeof( sz_net_rate ) );
    FormatShortMbps( p_sys->f_cur_mbps, sz_short_cur, sizeof( sz_short_cur ) );
    FormatShortMbps( f_vlc_in_mbps, sz_vlc_in, sizeof( sz_vlc_in ) );
    FormatShortMbps( p_sys->f_avg_mbps, sz_avg, sizeof( sz_avg ) );
    FormatShortMbps( p_sys->f_peak_mbps, sz_peak, sizeof( sz_peak ) );
    FormatShortMbps( f_dmx_mbps, sz_dmx, sizeof( sz_dmx ) );
    FormatBytes( p_snap->i_read_bytes, sz_total, sizeof( sz_total ) );
    FormatDuration( p_snap->i_time_us, sz_cur_t, sizeof( sz_cur_t ) );
    if( p_snap->i_length_us > 0 )
        FormatDuration( p_snap->i_length_us, sz_len_t, sizeof( sz_len_t ) );
    else
        snprintf( sz_len_t, sizeof( sz_len_t ), "LIVE" );
    BuildSparkline( p_sys, sz_spark, sizeof( sz_spark ) );

    int64_t i_total_pics = p_snap->i_displayed_pictures + p_snap->i_lost_pictures;
    double f_drop_pct = ( i_total_pics > 0 )
                        ? ( 100.0 * (double)p_snap->i_lost_pictures / (double)i_total_pics )
                        : 0.0;
    int i_drop_col = ( p_snap->i_lost_pictures == 0 ) ? HUD_COL_GREEN :
                     ( f_drop_pct < 1.0 )             ? HUD_COL_AMBER :
                                                        HUD_COL_RED;

    char sz_badge[28];
    if( p_snap->b_is_net )
        snprintf( sz_badge, sizeof( sz_badge ), " [%s]", p_snap->sz_scheme );
    else
        snprintf( sz_badge, sizeof( sz_badge ), " [LOCAL]" );

    if( b_compact )
    {
        char sz_dot[32];
        snprintf( sz_dot, sizeof( sz_dot ), "\xe2\x97\x8f %s  ", StateLabel( p_snap->i_state ) );
        char sz_spd[28];
        snprintf( sz_spd, sizeof( sz_spd ), "%s  ", sz_short_cur );
        char sz_meta[48];
        if( p_snap->b_has_video )
            snprintf( sz_meta, sizeof( sz_meta ), "  %ux%u@%.0f  ",
                      p_snap->i_width, p_snap->i_height, p_snap->f_fps );
        else
            snprintf( sz_meta, sizeof( sz_meta ), "  AUDIO  " );
        char sz_loss[24];
        snprintf( sz_loss, sizeof( sz_loss ), "%" PRId64 " lost", p_snap->i_lost_pictures );

        size_t i_cols = Utf8CharLen( sz_dot ) + Utf8CharLen( sz_spd ) +
                        SPEED_HISTORY_LEN + Utf8CharLen( sz_meta ) + Utf8CharLen( sz_loss );
        b.i_box_cols = (int)i_cols;

        HudAppendSeg( &b, sz_dot, StateColor( p_snap->i_state ), true );
        HudAppendSeg( &b, sz_spd, HUD_COL_GREEN, true );
        HudAppendSeg( &b, sz_spark, HUD_COL_TITLE, false );
        HudAppendSeg( &b, sz_meta, p_cfg->i_fg_color, false );
        HudAppendSeg( &b, sz_loss, i_drop_col, false );

        *pi_out_cols = b.i_box_cols;
        *pi_out_rows = 1;
        return b.p_head;
    }

    /* Full glass card (no trailing-space hacks; real YUVA rounded card behind) */
    char sz_hdr_l[48];
    snprintf( sz_hdr_l, sizeof( sz_hdr_l ), "STREAM STATS%s", sz_badge );
    char sz_hdr_r[32];
    snprintf( sz_hdr_r, sizeof( sz_hdr_r ), "\xe2\x97\x8f %s", StateLabel( p_snap->i_state ) );
    HudAppendSeg( &b, sz_hdr_l, HUD_COL_TITLE, true );
    int i_gap = b.i_box_cols - (int)Utf8CharLen( sz_hdr_l ) - (int)Utf8CharLen( sz_hdr_r );
    if( i_gap < 2 )
        i_gap = 2;
    if( i_gap > 44 )
        i_gap = 44;
    char sz_gap[48];
    memset( sz_gap, ' ', (size_t)i_gap );
    sz_gap[i_gap] = '\0';
    HudAppendSeg( &b, sz_gap, p_cfg->i_fg_color, false );
    HudAppendSeg( &b, sz_hdr_r, StateColor( p_snap->i_state ), true );
    HudNewline( &b );

    HudDividerRow( &b );

    /* Speed hero + sparkline */
    HudKVRow( &b, "Speed", sz_net_rate,
              p_sys->f_cur_mbps > 0.05 ? HUD_COL_GREEN : p_cfg->i_fg_color, true );

    HudAppendSeg( &b, "Trend    ", HUD_COL_LABEL, false );
    HudAppendSeg( &b, sz_spark, HUD_COL_TITLE, false );
    HudNewline( &b );

    char sz_line[96];
    snprintf( sz_line, sizeof( sz_line ), "%s / %s (%s)", sz_avg, sz_peak, sz_total );
    HudKVRow( &b, "Avg/Pk", sz_line, p_cfg->i_fg_color, false );

    snprintf( sz_line, sizeof( sz_line ), "In %s \xc2\xb7 Dmx %s", sz_vlc_in, sz_dmx );
    HudKVRow( &b, "Bitrate", sz_line, p_cfg->i_fg_color, false );

    int i_pkt_col = ( p_snap->i_demux_corrupted > 0 || p_snap->i_demux_discontinuity > 5 )
                    ? HUD_COL_AMBER : p_cfg->i_fg_color;
    snprintf( sz_line, sizeof( sz_line ), "%" PRId64 " read \xc2\xb7 %" PRId64 " err \xc2\xb7 %" PRId64 " dc",
              p_snap->i_read_packets, p_snap->i_demux_corrupted,
              p_snap->i_demux_discontinuity );
    HudKVRow( &b, "Packets", sz_line, i_pkt_col, false );

    HudDividerRow( &b );

    /* Video / Frames / Audio */
    if( p_snap->b_has_video )
        snprintf( sz_line, sizeof( sz_line ), "%s \xc2\xb7 %ux%u @ %.2f fps",
                  p_snap->sz_vcodec, p_snap->i_width, p_snap->i_height, p_snap->f_fps );
    else
        snprintf( sz_line, sizeof( sz_line ), "none" );
    HudKVRow( &b, "Video", sz_line, p_cfg->i_fg_color, false );

    snprintf( sz_line, sizeof( sz_line ), "%" PRId64 " disp \xc2\xb7 %" PRId64 " lost (%.2f%%)",
              p_snap->i_displayed_pictures, p_snap->i_lost_pictures, f_drop_pct );
    HudKVRow( &b, "Frames", sz_line, i_drop_col, false );

    if( p_snap->b_has_audio )
    {
        if( p_snap->i_sample_rate % 1000 == 0 )
            snprintf( sz_line, sizeof( sz_line ), "%s \xc2\xb7 %u kHz \xc2\xb7 %uch \xc2\xb7 %" PRId64 " lost",
                      p_snap->sz_acodec, p_snap->i_sample_rate / 1000, p_snap->i_channels,
                      p_snap->i_lost_abuffers );
        else
            snprintf( sz_line, sizeof( sz_line ), "%s \xc2\xb7 %.1f kHz \xc2\xb7 %uch \xc2\xb7 %" PRId64 " lost",
                      p_snap->sz_acodec, (double)p_snap->i_sample_rate / 1000.0, p_snap->i_channels,
                      p_snap->i_lost_abuffers );
    }
    else
        snprintf( sz_line, sizeof( sz_line ), "none" );
    HudKVRow( &b, "Audio", sz_line, p_snap->i_lost_abuffers > 0 ? HUD_COL_AMBER : p_cfg->i_fg_color, false );

    /* Source + time */
    char sz_host_short[34];
    TruncateAscii( sz_host_short, sizeof( sz_host_short ), p_snap->sz_host, 18 );
    snprintf( sz_line, sizeof( sz_line ), "%s \xc2\xb7 %s/%s", sz_host_short, sz_cur_t, sz_len_t );
    HudKVRow( &b, "Source", sz_line, HUD_COL_LABEL, false );

    HudDividerRow( &b );

    /* Subtle shortcut footer (last row, no trailing newline) */
    char sz_footer[96];
    snprintf( sz_footer, sizeof( sz_footer ), "%s Hide \xc2\xb7 %s Pos \xc2\xb7 %s Mode",
              p_sys->sz_toggle_label, p_sys->sz_pos_label, p_sys->sz_mode_label );
    if( Utf8CharLen( sz_footer ) > (size_t)b.i_box_cols )
        snprintf( sz_footer, sizeof( sz_footer ), "%s Hide \xc2\xb7 Pos \xc2\xb7 Mode",
                  p_sys->sz_toggle_label );
    HudAppendSeg( &b, sz_footer, HUD_COL_MUTED, false );

    *pi_out_cols = b.i_box_cols;
    *pi_out_rows = b.i_rows + 1;
    return b.p_head;
}

static int PositionToAlign( int i_pos )
{
    switch( i_pos )
    {
        case 1:  return SUBPICTURE_ALIGN_TOP    | SUBPICTURE_ALIGN_RIGHT;
        case 2:  return SUBPICTURE_ALIGN_BOTTOM | SUBPICTURE_ALIGN_RIGHT;
        case 3:  return SUBPICTURE_ALIGN_BOTTOM | SUBPICTURE_ALIGN_LEFT;
        default: return SUBPICTURE_ALIGN_TOP    | SUBPICTURE_ALIGN_LEFT;
    }
}

/*****************************************************************************
 * SubSource callback (called by VLC's SPU thread)
 *****************************************************************************/
static subpicture_t *SubSource( filter_t *p_filter, vlc_tick_t date )
{
    filter_sys_t *p_sys = p_filter->p_sys;

    vlc_mutex_lock( &g_state_lock );
    bool     b_visible = g_b_visible;
    bool     b_compact = g_b_compact;
    int      i_pos     = g_i_position;
    uint64_t u_gen     = g_u_generation;
    vlc_mutex_unlock( &g_state_lock );

    vlc_mutex_lock( &p_sys->lock );

    bool b_state_changed = ( u_gen != p_sys->u_last_gen );

    /* Overlay hidden */
    if( !b_visible )
    {
        if( !b_state_changed && p_sys->b_cleared_once )
        {
            vlc_mutex_unlock( &p_sys->lock );
            return NULL;
        }
        p_sys->u_last_gen = u_gen;
        p_sys->b_cleared_once = true;
        vlc_mutex_unlock( &p_sys->lock );

        /* Emit one empty ephemeral subpic to clear the channel immediately */
        subpicture_t *p_clear = filter_NewSubpicture( p_filter );
        if( !p_clear )
            return NULL;
        p_clear->i_start   = date;
        p_clear->i_stop    = date + 100000;
        p_clear->b_ephemer = true;
        p_clear->b_fade    = false;
        p_clear->p_region  = NULL;
        return p_clear;
    }

    vlc_tick_t i_now_us = mdate();
    if( !b_state_changed && p_sys->i_last_update_us > 0 &&
        ( i_now_us - p_sys->i_last_update_us ) < p_sys->i_refresh_us )
    {
        vlc_mutex_unlock( &p_sys->lock );
        return NULL;
    }

    p_sys->u_last_gen       = u_gen;
    p_sys->b_cleared_once   = false;
    p_sys->i_last_update_us = i_now_us;

    stats_snapshot_t snap;
    ReadSnapshot( p_filter, &snap );
    UpdateSpeedTracking( p_sys, &snap, i_now_us );

    int i_ref_w = ( snap.i_width > 0 && snap.i_height > 0 ) ? (int)snap.i_width : 0;
    int i_ref_h = ( snap.i_width > 0 && snap.i_height > 0 ) ? (int)snap.i_height : 0;
    int i_calc_h = i_ref_h > 0 ? i_ref_h : 1080;

    int i_font_px;
    if( p_sys->i_font_size > 0 )
        i_font_px = p_sys->i_font_size;
    else
        i_font_px = (int)lround( (double)i_calc_h * (double)p_sys->f_rel_size / 100.0 );
    if( i_font_px < 12 )
        i_font_px = 12;
    if( i_font_px > 72 )
        i_font_px = 72;

    hud_style_cfg_t style_cfg = {
        .i_fg_color   = p_sys->i_fg_color,
        .i_bg_color   = p_sys->i_bg_color,
        .i_bg_opacity = p_sys->i_bg_opacity,
        .i_font_px    = i_font_px,
    };
    int i_cols = 0, i_rows = 0;
    text_segment_t *p_text = BuildHudSegments( p_sys, &snap, b_compact, &style_cfg,
                                               &i_cols, &i_rows );

    int i_margin_cfg     = p_sys->i_margin;
    int i_bg_color       = p_sys->i_bg_color;
    uint8_t i_bg_opacity = p_sys->i_bg_opacity;
    vlc_tick_t i_hold_us = p_sys->i_refresh_us * 4;
    if( i_hold_us < 2000000 )
        i_hold_us = 2000000;

    vlc_mutex_unlock( &p_sys->lock );

    if( !p_text )
        return NULL;

    subpicture_t *p_spu = filter_NewSubpicture( p_filter );
    if( !p_spu )
    {
        text_segment_ChainDelete( p_text );
        return NULL;
    }

    video_format_t fmt;
    video_format_Init( &fmt, VLC_CODEC_TEXT );
    fmt.i_sar_num = 1;
    fmt.i_sar_den = 1;

    subpicture_region_t *p_fg = subpicture_region_New( &fmt );
    if( !p_fg )
    {
        text_segment_ChainDelete( p_text );
        subpicture_Delete( p_spu );
        return NULL;
    }

    /* Geometry scaled identically for 720p, 1080p, 1440p, and 4K */
    int i_pad_x   = (int)lround( (double)i_font_px * 0.85 );
    int i_pad_y   = (int)lround( (double)i_font_px * ( b_compact ? 0.45 : 0.62 ) );
    int i_char_w  = (int)ceil( (double)i_font_px * 0.55 );
    int i_line_h  = (int)ceil( (double)i_font_px * 1.07 );
    int i_accent  = ( i_font_px >= 28 ) ? 3 : 2;
    int i_radius  = (int)lround( (double)i_font_px * ( b_compact ? 0.48 : 0.50 ) );
    if( i_pad_x < 10 ) i_pad_x = 10;
    if( i_pad_y < 8 )  i_pad_y = 8;

    int i_card_w  = i_cols * i_char_w + i_pad_x * 2;
    int i_card_h  = i_rows * i_line_h + i_pad_y * 2 + ( b_compact ? 0 : i_accent );
    int i_margin  = ( i_ref_h > 0 )
                    ? (int)lround( (double)i_margin_cfg * (double)i_ref_h / 1080.0 )
                    : i_margin_cfg;

    int i_card_x = i_margin;
    int i_card_y = i_margin;
    if( i_ref_w > 0 && i_ref_h > 0 )
    {
        if( i_pos == 1 || i_pos == 2 )
            i_card_x = i_ref_w - i_margin - i_card_w;
        if( i_pos == 2 || i_pos == 3 )
            i_card_y = i_ref_h - i_margin - i_card_h;
        if( i_card_x < 0 ) i_card_x = 0;
        if( i_card_y < 0 ) i_card_y = 0;
    }

    p_fg->p_text       = p_text;
    p_fg->i_align      = ( i_ref_w > 0 && i_ref_h > 0 )
                         ? ( SUBPICTURE_ALIGN_TOP | SUBPICTURE_ALIGN_LEFT )
                         : PositionToAlign( i_pos );
    p_fg->i_text_align = SUBPICTURE_ALIGN_LEFT;
    p_fg->i_x          = i_card_x + i_pad_x;
    p_fg->i_y          = i_card_y + i_pad_y + ( b_compact ? 0 : i_accent );
    p_fg->i_alpha      = 255;
    p_fg->b_noregionbg = true;

    subpicture_region_t *p_bg = NULL;
    if( i_bg_opacity > 0 )
    {
        uint32_t i_accent_col = StateColor( snap.b_has_input ? snap.i_state : PLAYING_S );
        uint8_t i_bd_alpha = (uint8_t)( i_bg_opacity > 215 ? 235 : i_bg_opacity + 20 );
        p_bg = CreateCardRegion( i_card_w, i_card_h, i_radius,
                                 (uint32_t)( i_bg_color & 0xFFFFFF ), i_bg_opacity,
                                 HUD_COL_BORDER, i_bd_alpha,
                                 i_accent_col, b_compact ? 0 : i_accent );
    }

    if( p_bg )
    {
        p_bg->i_align = p_fg->i_align;
        p_bg->i_x     = i_card_x;
        p_bg->i_y     = i_card_y;
        p_bg->p_next  = p_fg;
        p_spu->p_region = p_bg;
    }
    else
    {
        p_spu->p_region = p_fg;
    }

    p_spu->i_start                   = date;
    p_spu->i_stop                    = date + i_hold_us;
    p_spu->b_ephemer                 = true;
    p_spu->b_fade                    = false;
    p_spu->b_absolute                = false;
    p_spu->b_subtitle                = false;
    p_spu->i_alpha                   = 255;
    p_spu->i_original_picture_width  = i_ref_w;
    p_spu->i_original_picture_height = i_ref_h;

    return p_spu;
}

/*****************************************************************************
 * Open / Close
 *****************************************************************************/
static int Open( vlc_object_t *p_this )
{
    filter_t *p_filter = (filter_t *)p_this;
    filter_sys_t *p_sys = calloc( 1, sizeof( *p_sys ) );
    if( !p_sys )
        return VLC_ENOMEM;

    vlc_mutex_init( &p_sys->lock );

    p_sys->i_toggle_key = LoadHotkey( p_filter, CFG_PREFIX "key",
                                      KEY_TOGGLE_DEFAULT,
                                      p_sys->sz_toggle_label,
                                      sizeof( p_sys->sz_toggle_label ) );
    p_sys->i_alt_toggle_key = LoadHotkey( p_filter, CFG_PREFIX "alt-key",
                                          "Ctrl+Alt+d",
                                          p_sys->sz_alt_toggle_label,
                                          sizeof( p_sys->sz_alt_toggle_label ) );
    p_sys->i_pos_key    = LoadHotkey( p_filter, CFG_PREFIX "pos-key",
                                      KEY_POS_DEFAULT,
                                      p_sys->sz_pos_label,
                                      sizeof( p_sys->sz_pos_label ) );
    p_sys->i_mode_key   = LoadHotkey( p_filter, CFG_PREFIX "mode-key",
                                      KEY_MODE_DEFAULT,
                                      p_sys->sz_mode_label,
                                      sizeof( p_sys->sz_mode_label ) );

    int64_t i_refresh_ms = var_InheritInteger( p_filter, CFG_PREFIX "refresh" );
    if( i_refresh_ms < 100 )
        i_refresh_ms = 100;
    if( i_refresh_ms > 5000 )
        i_refresh_ms = 5000;
    p_sys->i_refresh_us = (vlc_tick_t)i_refresh_ms * 1000;

    p_sys->i_margin     = (int)var_InheritInteger( p_filter, CFG_PREFIX "margin" );
    p_sys->i_font_size  = (int)var_InheritInteger( p_filter, CFG_PREFIX "font-size" );
    int i_rel           = (int)var_InheritInteger( p_filter, CFG_PREFIX "rel-size" );
    if( i_rel < 10 )
        i_rel = 22;
    p_sys->f_rel_size   = (float)i_rel / 10.0f;
    p_sys->i_fg_color   = (int)var_InheritInteger( p_filter, CFG_PREFIX "fg-color" );
    p_sys->i_bg_color   = (int)var_InheritInteger( p_filter, CFG_PREFIX "bg-color" );
    int i_opacity       = (int)var_InheritInteger( p_filter, CFG_PREFIX "bg-opacity" );
    if( i_opacity < 0 )
        i_opacity = 0;
    if( i_opacity > 255 )
        i_opacity = 255;
    p_sys->i_bg_opacity = (uint8_t)i_opacity;

    /* Initialize persistent state once per VLC session */
    vlc_mutex_lock( &g_state_lock );
    if( !g_b_initialized )
    {
        g_b_visible     = var_InheritBool( p_filter, CFG_PREFIX "visible" );
        g_b_compact     = var_InheritBool( p_filter, CFG_PREFIX "compact" );
        g_i_position    = (int)( var_InheritInteger( p_filter, CFG_PREFIX "position" ) % 4 );
        if( g_i_position < 0 )
            g_i_position = 0;
        g_b_initialized = true;
    }
    p_sys->u_last_gen = g_u_generation - 1;
    vlc_mutex_unlock( &g_state_lock );

    p_filter->p_sys = p_sys;
    p_filter->pf_sub_source = SubSource;

    if( p_filter->obj.libvlc )
        var_AddCallback( p_filter->obj.libvlc, "key-pressed", KeyCallback, p_filter );

    msg_Info( p_filter,
              "Stream Stats loaded | Toggle: %s (alt: %s) | Corner: %s | Mode: %s",
              p_sys->sz_toggle_label, p_sys->sz_alt_toggle_label,
              p_sys->sz_pos_label, p_sys->sz_mode_label );

    return VLC_SUCCESS;
}

static void Close( vlc_object_t *p_this )
{
    filter_t *p_filter = (filter_t *)p_this;
    filter_sys_t *p_sys = p_filter->p_sys;

    if( p_filter->obj.libvlc )
        var_DelCallback( p_filter->obj.libvlc, "key-pressed", KeyCallback, p_filter );

    vlc_mutex_destroy( &p_sys->lock );
    free( p_sys );
}

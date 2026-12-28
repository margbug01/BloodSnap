#ifndef BLOODSNAP_MAC_BRIDGE_RECORDING_H
#define BLOODSNAP_MAC_BRIDGE_RECORDING_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Additional event inbox codes for LongShot & Screen Recording */
#define BLOODSNAP_EVENT_MENU_RECORD_MP4     7u
#define BLOODSNAP_EVENT_MENU_RECORD_GIF     8u
#define BLOODSNAP_EVENT_MENU_TRANSLATE      9u
#define BLOODSNAP_EVENT_MENU_COLLAGE        11u
#define BLOODSNAP_EVENT_MENU_SHELF          12u
#define BLOODSNAP_EVENT_MENU_HISTORY        13u
#define BLOODSNAP_EVENT_MENU_SETTINGS       14u
#define BLOODSNAP_EVENT_MENU_CHECK_UPDATE   15u

#define BLOODSNAP_EVENT_LONGSHOT_AUTO       40u
#define BLOODSNAP_EVENT_LONGSHOT_MANUAL     41u
#define BLOODSNAP_EVENT_LONGSHOT_UNDO       42u
#define BLOODSNAP_EVENT_LONGSHOT_STOP       43u
#define BLOODSNAP_EVENT_LONGSHOT_COPY       44u
#define BLOODSNAP_EVENT_LONGSHOT_SAVE       45u
#define BLOODSNAP_EVENT_LONGSHOT_AXIS       46u

#define BLOODSNAP_EVENT_REC_STOP            50u
#define BLOODSNAP_EVENT_REC_PAUSE_TOGGLE    51u
#define BLOODSNAP_EVENT_REC_CANCEL          52u
#define BLOODSNAP_EVENT_REC_TRIM_EXPORT     53u
#define BLOODSNAP_EVENT_REC_TRIM_CLOSED     54u
/* Global Quartz x/y, requested FPS and system sound for the prepared region. */
#define BLOODSNAP_EVENT_REC_BEGIN           55u

/* ---- LongShot SCStream Sampler, 60Hz Synthetic Scroll & Live Preview (mac_longshot.m) ---- */
double bloodsnap_mac_longshot_window(uint32_t display, double x, double y, double w, double h,
                                double *wx, double *wy, double *ww, double *wh);
int32_t bloodsnap_mac_longshot_stream_start(
    uint32_t display_id,
    double x,
    double y,
    double w,
    double h,
    uint32_t fps,
    int32_t horizontal
);
int32_t bloodsnap_mac_longshot_stream_poll_frame(
    uint32_t *out_w,
    uint32_t *out_h,
    uint64_t *out_seq,
    uint64_t *out_token,
    uint64_t *out_len
);
void bloodsnap_mac_longshot_stream_stop(void);
void bloodsnap_mac_longshot_committed(int32_t save);
void bloodsnap_mac_longshot_store_close(void);
int32_t bloodsnap_mac_longshot_pressure(void);
int32_t bloodsnap_mac_longshot_append(const uint8_t *strip, uint64_t bytes, const uint8_t *frame,
                                 uint64_t frame_bytes, uint64_t keep, uint32_t width, int32_t top, int32_t horizontal);
int32_t bloodsnap_mac_longshot_pop(uint8_t *frame, uint64_t bytes);
int32_t bloodsnap_mac_longshot_render(const uint8_t *low, uint64_t low_bytes, const uint8_t *high,
                                 uint64_t high_bytes, uint32_t width, uint32_t height, int32_t top,
                                 int32_t bottom, uint32_t before, uint32_t after, int32_t horizontal,
                                 double scale, int32_t action, const uint8_t *status, uint64_t status_len);

/* 60Hz synthetic scroll event with scrollCount tagging + input activity clock */
int32_t bloodsnap_mac_post_synthetic_scroll(
    double screen_x,
    double screen_y,
    int32_t delta_y,
    int32_t delta_x,
    uint32_t scroll_count
);
double bloodsnap_mac_seconds_since_user_input(void);

/* Live floating LongShot preview NSPanel */
int32_t bloodsnap_mac_longshot_preview_show(double anchor_x, double anchor_y);
int32_t bloodsnap_mac_longshot_preview_update(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    const uint8_t *status_utf8,
    uint64_t status_len
);
void bloodsnap_mac_longshot_preview_close(void);

/* ---- Screen recording and trim. GIF mode records a silent MP4 source for export. ---- */
void bloodsnap_mac_rec_recover(void);
int32_t bloodsnap_mac_rec_mic_enabled(void);
void bloodsnap_mac_rec_cancel_live(void);
int32_t bloodsnap_mac_rec_start_live(
    uint32_t display_id,
    double x,
    double y,
    double w,
    double h,
    int32_t is_gif,
    uint32_t fps,
    int32_t capture_sys_audio,
    int32_t capture_mic,
    const uint8_t *out_path,
    uint64_t out_path_len
);
int32_t bloodsnap_mac_rec_pause_toggle(void);
int32_t bloodsnap_mac_rec_stop_live(
    uint32_t *out_frames,
    double *out_duration_sec,
    uint64_t *out_token,
    uint64_t *out_len
);

/* Headless / deterministic encoders for testing & direct frame pipelines */
int32_t bloodsnap_mac_rec_encode_mp4_frames(
    const uint8_t *frames_rgba,
    uint64_t frames_len,
    uint32_t width,
    uint32_t height,
    uint32_t frame_count,
    uint32_t fps,
    const uint8_t *out_path,
    uint64_t out_path_len
);
int32_t bloodsnap_mac_rec_encode_sparse_gif(
    const uint8_t *frames_rgba,
    uint64_t frames_len,
    uint32_t width,
    uint32_t height,
    uint32_t frame_count,
    uint32_t delay_cs,
    uint64_t *out_token,
    uint64_t *out_len
);

/* Lossless trim / crop / speed / MP4->GIF exporter (AVMutableComposition + AVAssetExportSession) */
int32_t bloodsnap_mac_rec_export_clip(
    const uint8_t *src_path,
    uint64_t src_path_len,
    const uint8_t *dst_path,
    uint64_t dst_path_len,
    double trim_start_sec,
    double trim_end_sec,
    double speed_mult,
    int32_t crop_x,
    int32_t crop_y,
    int32_t crop_w,
    int32_t crop_h,
    int32_t to_gif
);

/* Recording HUD (click-through border, ready controls, live ink) & Trim Window */
int32_t bloodsnap_mac_rec_hud_show(double x, double y, double w, double h, uint32_t is_gif);
void bloodsnap_mac_rec_hud_close(void);
int32_t bloodsnap_mac_rec_trim_show(const uint8_t *media_path, uint64_t media_path_len);
void bloodsnap_mac_rec_trim_close(void);
int32_t bloodsnap_mac_rec_recovered_dir(uint64_t *out_token, uint64_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* BLOODSNAP_MAC_BRIDGE_RECORDING_H */

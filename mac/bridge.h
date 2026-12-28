#ifndef BLOODSNAP_MAC_BRIDGE_H
#define BLOODSNAP_MAC_BRIDGE_H

#include <CoreGraphics/CGGeometry.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Status codes returned across the bloodsnap_mac C ABI. */
#define BLOODSNAP_MAC_OK                0
#define BLOODSNAP_MAC_CANCELLED         1
#define BLOODSNAP_MAC_ERR_INVALID_ARG  (-1)
#define BLOODSNAP_MAC_ERR_FAILED       (-2)
#define BLOODSNAP_MAC_ERR_NO_PERMISSION (-3)
#define BLOODSNAP_MAC_ERR_NO_APP       (-4)
#define BLOODSNAP_MAC_ERR_NOT_FOUND    (-5)
#define BLOODSNAP_MAC_ERR_INVALID_URL  (-6)
#define BLOODSNAP_MAC_ERR_TIMEOUT      (-7)
#define BLOODSNAP_MAC_ERR_UNSUPPORTED  (-8)

/* Color space tags aligned with bloodsnap_core.ColorSpaceKind. */
#define BLOODSNAP_CS_SRGB              0
#define BLOODSNAP_CS_DISPLAY_P3        1
#define BLOODSNAP_CS_UNKNOWN           2

/* Annotation command kinds aligned with bloodsnap_core.ToolKind.
 * Each command record is 12 doubles:
 * [cmd_kind, x1, y1, x2, y2, r, g, b, a, stroke_w, extra1, extra2]
 */
#define BLOODSNAP_CMD_RECT             1
#define BLOODSNAP_CMD_ELLIPSE          2
#define BLOODSNAP_CMD_ARROW            3
#define BLOODSNAP_CMD_LINE             4
#define BLOODSNAP_CMD_PEN              5
#define BLOODSNAP_CMD_MARKER           6
#define BLOODSNAP_CMD_TEXT             7
#define BLOODSNAP_CMD_COUNTER          8
#define BLOODSNAP_CMD_MOSAIC           9
#define BLOODSNAP_CMD_BLUR             10
#define BLOODSNAP_CMD_SPOTLIGHT        11
#define BLOODSNAP_CMD_CROP             12

/* Event inbox codes (BloodSnapEvent). */
#define BLOODSNAP_EVENT_NONE               0u
#define BLOODSNAP_EVENT_MENU_CAPTURE_AREA  1u
#define BLOODSNAP_EVENT_MENU_CAPTURE_FULL  2u
#define BLOODSNAP_EVENT_MENU_LONG_SHOT     3u
#define BLOODSNAP_EVENT_MENU_PIN_CLIPBOARD 4u
#define BLOODSNAP_EVENT_MENU_CAPTURE_OCR   5u
#define BLOODSNAP_EVENT_MENU_QUIT          6u
#define BLOODSNAP_EVENT_HOTKEY             10u
#define BLOODSNAP_EVENT_OVERLAY_CANCEL     20u
#define BLOODSNAP_EVENT_OVERLAY_COPY       21u
#define BLOODSNAP_EVENT_OVERLAY_SAVE       22u
#define BLOODSNAP_EVENT_OVERLAY_PIN        23u
#define BLOODSNAP_EVENT_OVERLAY_OCR        24u
#define BLOODSNAP_EVENT_OVERLAY_COPIED_META 25u
#define BLOODSNAP_EVENT_OVERLAY_SAVED_META  26u
#define BLOODSNAP_EVENT_OVERLAY_OCR_DONE    27u
#define BLOODSNAP_EVENT_PIN_COPY           30u
#define BLOODSNAP_EVENT_PIN_SAVE           31u
#define BLOODSNAP_EVENT_PIN_OCR            32u
#define BLOODSNAP_EVENT_PIN_CLOSED         33u

/* Defensive limits. */
#define BLOODSNAP_MAC_MAX_BUF_BYTES        ((uint64_t)134217728u) /* 128 MiB */
#define BLOODSNAP_MAC_MAX_TEXT_BYTES       ((uint64_t)1048576u)   /* 1 MiB */
#define BLOODSNAP_MAC_MAX_SECRET_BYTES     ((uint64_t)65536u)     /* 64 KiB */

/* ---- Version and runtime environment probes (mac_app.m) ---- */
uint32_t bloodsnap_mac_abi_version(void);
double bloodsnap_mac_main_screen_scale(void);
int32_t bloodsnap_mac_has_screen_capture_permission(void);
int32_t bloodsnap_mac_has_tcc_cdhash(void);

/* ---- Token-handle byte-buffer store (mac_app.m) ---- */
int32_t bloodsnap_mac_buf_store_bytes(
    const void *data,
    uint64_t len,
    uint64_t *out_token,
    uint64_t *out_len
);
uint64_t bloodsnap_mac_buf_copy(uint64_t token, uint8_t *out, uint64_t out_cap);
void bloodsnap_mac_buf_free(uint64_t token);

/* ---- Thread-safe event inbox ring buffer (mac_app.m) ---- */
int32_t bloodsnap_mac_event_push(
    uint32_t kind,
    int64_t param1,
    int64_t param2,
    int64_t param3,
    int64_t param4,
    uint64_t token,
    uint64_t len
);
int32_t bloodsnap_mac_event_push_bytes(
    uint32_t kind,
    int64_t param1,
    int64_t param2,
    int64_t param3,
    int64_t param4,
    const uint8_t *payload,
    uint64_t payload_len
);
int32_t bloodsnap_mac_poll_event(
    uint32_t *out_kind,
    int64_t *out_param1,
    int64_t *out_param2,
    int64_t *out_param3,
    int64_t *out_param4,
    uint64_t *out_token,
    uint64_t *out_len
);
void bloodsnap_mac_event_clear(void);

/* ---- Menu-bar app shell, hotkeys, ToastHUD & system utilities (mac_app.m) ---- */
int32_t bloodsnap_mac_app_init(void);
int32_t bloodsnap_mac_pump_events(uint32_t timeout_ms);
int32_t bloodsnap_mac_register_hotkey(uint32_t id, uint32_t keycode, uint32_t modifiers);
int32_t bloodsnap_mac_unregister_hotkey(uint32_t id);
void bloodsnap_mac_unregister_all_hotkeys(void);
/* Pass the UTF-8 title and its byte count together across the bridge. */
#define BLOODSNAP_TOAST_TITLE(suffix) (const uint8_t *)("BloodSnap" suffix), (sizeof("BloodSnap" suffix) - 1)
int32_t bloodsnap_mac_show_toast(
    const uint8_t *title,
    uint64_t title_len,
    const uint8_t *body,
    uint64_t body_len,
    uint32_t duration_ms
);
void bloodsnap_mac_longshot_launch(uint32_t display, CGRect bounds);
int32_t bloodsnap_mac_longshot_worker_init(void);
int32_t bloodsnap_mac_longshot_worker_result(void);
void bloodsnap_mac_longshot_shutdown(void);
void *bloodsnap_mac_longshot_take_thumbnail(void);
int32_t bloodsnap_mac_save_panel(
    const uint8_t *default_name,
    uint64_t default_name_len,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_open_url(const uint8_t *url, uint64_t url_len);
int32_t bloodsnap_mac_reveal_file(const uint8_t *path, uint64_t path_len);

/* ---- ScreenCaptureKit, Window AutoSnap, ImageIO, Pasteboard, vImage Render (mac_capture.m) ---- */
int32_t bloodsnap_mac_capture_display_cgimage(
    uint32_t display_id,
    void **out_cgimage,
    double *out_scale,
    int32_t *out_cs
);
int32_t bloodsnap_mac_capture_and_begin_overlay(
    uint32_t display_id,
    uint32_t action,
    const uint8_t *lang_tag,
    uint64_t lang_len
);
int32_t bloodsnap_mac_capture_display_rgba(
    uint32_t display_id,
    uint32_t *out_w,
    uint32_t *out_h,
    double *out_scale,
    int32_t *out_cs,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_list_window_rects(uint64_t *out_token, uint64_t *out_len);
int32_t bloodsnap_mac_encode_png_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    int32_t color_space,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_encode_jpeg_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    int32_t color_space,
    double quality,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_decode_image_rgba(
    const uint8_t *bytes,
    uint64_t len,
    uint32_t *out_w,
    uint32_t *out_h,
    double *out_scale,
    int32_t *out_cs,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_clipboard_write_png(const uint8_t *png, uint64_t len);
int32_t bloodsnap_mac_clipboard_write_text(const uint8_t *utf8, uint64_t len);
int32_t bloodsnap_mac_clipboard_read_png(uint64_t *out_token, uint64_t *out_len);
int32_t bloodsnap_mac_clipboard_read_text(uint64_t *out_token, uint64_t *out_len);
int32_t bloodsnap_mac_render_annotations_rgba(
    const uint8_t *base_rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    const double *cmds_f64,
    uint64_t cmds_f64_len,
    uint64_t *out_token,
    uint64_t *out_len
);

/* ---- Fullscreen Freeze Overlay & Floating Pin Window (mac_overlay.m) ---- */
int32_t bloodsnap_mac_overlay_begin_cgimage(
    void *cgimage_ptr,
    double scale,
    int32_t color_space,
    const double *snap_rects_f64,
    uint64_t snap_f64_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
);
int32_t bloodsnap_mac_overlay_debug_render_toolbar(
    const uint8_t *out_png_path,
    uint64_t path_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
);
int32_t bloodsnap_mac_quick_access_show_cgimage(
    void *cgimage_ptr,
    const uint8_t *title_utf8,
    uint64_t title_len
);
int32_t bloodsnap_mac_overlay_begin(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    const double *snap_rects_f64,
    uint64_t snap_f64_len
);
void bloodsnap_mac_overlay_close(void);
int32_t bloodsnap_mac_pin_show(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    double x,
    double y,
    uint32_t *out_pin_id
);
int32_t bloodsnap_mac_pin_close(uint32_t pin_id);
void bloodsnap_mac_pin_close_all(void);

/* ---- Vision OCR/Barcode, NSURLSession HTTPS, CommonCrypto, Keychain, Dict & AX (mac_vision_net.m) ---- */
int32_t bloodsnap_mac_vision_ocr_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    int32_t accurate,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_vision_worker_serve(void);
void bloodsnap_mac_vision_worker_prewarm(void);
void bloodsnap_mac_vision_worker_shutdown(void);
int32_t bloodsnap_mac_vision_ocr_persistent_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    int32_t accurate,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_vision_ocr_async_cgimage(
    void *cgimage_ptr,
    double scale,
    int32_t accurate,
    int32_t result_mode,
    CGRect screen_rect
);
void bloodsnap_mac_vision_ocr_clear_cached_cgimage(void);
int32_t bloodsnap_mac_http_post_json(
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *auth_header,
    uint64_t auth_len,
    const uint8_t *body,
    uint64_t body_len,
    uint32_t timeout_ms,
    int32_t *out_status,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_http_get(
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *auth_header,
    uint64_t auth_len,
    uint32_t timeout_ms,
    int32_t *out_status,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_sha256(
    const uint8_t *data,
    uint64_t len,
    uint8_t *out_32,
    uint64_t out_cap
);
int32_t bloodsnap_mac_hmac_sha256(
    const uint8_t *key,
    uint64_t key_len,
    const uint8_t *data,
    uint64_t data_len,
    uint8_t *out_32,
    uint64_t out_cap
);
int32_t bloodsnap_mac_keychain_set(
    const uint8_t *service,
    uint64_t service_len,
    const uint8_t *account,
    uint64_t account_len,
    const uint8_t *secret,
    uint64_t secret_len
);
int32_t bloodsnap_mac_keychain_get(
    const uint8_t *service,
    uint64_t service_len,
    const uint8_t *account,
    uint64_t account_len,
    uint8_t *out,
    uint64_t out_cap,
    uint64_t *out_len
);
int32_t bloodsnap_mac_keychain_delete(
    const uint8_t *service,
    uint64_t service_len,
    const uint8_t *account,
    uint64_t account_len
);
int32_t bloodsnap_mac_dict_lookup(
    const uint8_t *word,
    uint64_t word_len,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_ax_selected_text(uint64_t *out_token, uint64_t *out_len);

#include "bridge_recording.h"
#include "bridge_windows.h"

#ifdef __cplusplus
}
#endif

#endif /* BLOODSNAP_MAC_BRIDGE_H */

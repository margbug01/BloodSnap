#ifndef BLOODSNAP_MAC_BRIDGE_WINDOWS_H
#define BLOODSNAP_MAC_BRIDGE_WINDOWS_H

#include <CoreGraphics/CoreGraphics.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOODSNAP_EVENT_MENU_PERMISSIONS     16u

/* Additional event inbox codes for full UI suite & SSE streaming */
#define BLOODSNAP_EVENT_SSE_CHUNK            60u
#define BLOODSNAP_EVENT_SSE_DONE             61u
#define BLOODSNAP_EVENT_SSE_ERROR            62u

#define BLOODSNAP_EVENT_TRANSLATE_SUBMIT     70u
#define BLOODSNAP_EVENT_TRANSLATE_SPEAK      71u
#define BLOODSNAP_EVENT_TRANSLATE_CLOSED     72u

#define BLOODSNAP_EVENT_SELECTION_ACTION     75u

#define BLOODSNAP_EVENT_OCR_COPY_TEXT        80u
#define BLOODSNAP_EVENT_OCR_TRANSLATE        81u
#define BLOODSNAP_EVENT_OCR_CLOSED           82u

#define BLOODSNAP_EVENT_SETTINGS_SAVED       85u
#define BLOODSNAP_EVENT_SETTINGS_CLOSED      86u

#define BLOODSNAP_EVENT_COLLAGE_LAYOUT       90u
#define BLOODSNAP_EVENT_COLLAGE_CLOSED       91u

#define BLOODSNAP_EVENT_SHELF_ITEM_COPY      95u
#define BLOODSNAP_EVENT_SHELF_ITEM_DELETE    96u
#define BLOODSNAP_EVENT_SHELF_CLOSED         97u

#define BLOODSNAP_EVENT_HISTORY_SELECT       100u
#define BLOODSNAP_EVENT_HISTORY_CLOSED       101u

#define BLOODSNAP_EVENT_PERMISSION_RELAUNCH  105u
#define BLOODSNAP_EVENT_PERMISSION_CLOSED    106u

/* Permission kinds & status codes */
#define BLOODSNAP_PERM_ALL                   0
#define BLOODSNAP_PERM_SCREEN_RECORDING      1
#define BLOODSNAP_PERM_ACCESSIBILITY         2
#define BLOODSNAP_PERM_MICROPHONE            3

#define BLOODSNAP_PERM_STATUS_NOT_DETERMINED 0
#define BLOODSNAP_PERM_STATUS_GRANTED        1
#define BLOODSNAP_PERM_STATUS_DENIED         2

/* ---- Dual-pane OCR & LiveText window + LaTeX WKWebView window ---- */
int32_t bloodsnap_mac_ocr_window_show(
    const uint8_t *rgba,
    uint64_t rgba_len,
    uint32_t w,
    uint32_t h,
    const double *boxes_f64,
    uint64_t boxes_f64_len,
    const uint8_t *text_utf8,
    uint64_t text_len,
    const uint8_t *observation_utf8,
    uint64_t observation_len
);
int32_t bloodsnap_mac_ocr_window_show_cached(
    const double *boxes_f64,
    uint64_t boxes_f64_len,
    const uint8_t *text_utf8,
    uint64_t text_len,
    const uint8_t *observation_utf8,
    uint64_t observation_len
);
void bloodsnap_mac_ocr_window_close(void);

int32_t bloodsnap_mac_latex_window_show(
    const uint8_t *latex_utf8,
    uint64_t latex_len,
    const uint8_t *html_utf8,
    uint64_t html_len
);
void bloodsnap_mac_latex_window_close(void);

/* ---- Floating Multi-Engine Translation Window, Streaming SSE, TTS & NL ---- */
int32_t bloodsnap_mac_translate_profile_pending(void);
int32_t bloodsnap_mac_translate_native(const uint8_t *source, uint64_t length, int32_t replace, int32_t configured);
void bloodsnap_language_image(CGImageRef image, double scale, int mode, CGRect anchor);
int32_t bloodsnap_mac_translate_window_show(
    const uint8_t *source_utf8,
    uint64_t source_len,
    const uint8_t *result_utf8,
    uint64_t result_len
);
int32_t bloodsnap_mac_translate_window_update(
    const uint8_t *result_utf8,
    uint64_t result_len,
    const uint8_t *status_utf8,
    uint64_t status_len
);
void bloodsnap_mac_translate_window_close(void);

int32_t bloodsnap_mac_http_stream_post_start(
    uint64_t stream_id,
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *auth_header,
    uint64_t auth_len,
    const uint8_t *body,
    uint64_t body_len,
    uint32_t timeout_ms
);
void bloodsnap_mac_http_stream_cancel(uint64_t stream_id);

int32_t bloodsnap_mac_tts_speak(
    const uint8_t *text_utf8,
    uint64_t text_len,
    const uint8_t *lang_bcp47,
    uint64_t lang_len
);
void bloodsnap_mac_tts_stop(void);
int32_t bloodsnap_mac_nl_detect_language(
    const uint8_t *text_utf8,
    uint64_t text_len,
    uint64_t *out_token,
    uint64_t *out_len
);

/* ---- Selection Bubble, Extended AX Reader, Input Replacement & Frontmost App ---- */
int32_t bloodsnap_mac_selection_bubble_show(double x, double y, int32_t editable);
void bloodsnap_mac_selection_bubble_close(void);
int32_t bloodsnap_mac_ax_read_selection_ex(
    int32_t *out_is_secure,
    int32_t *out_is_editable,
    int32_t *out_front_pid,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_input_replace_paste_to_pid(int32_t pid, const uint8_t *utf8, uint64_t len);
int32_t bloodsnap_mac_frontmost_app_info(int32_t *out_pid, uint64_t *out_token, uint64_t *out_len);

/* ---- Collage Studio, Notch-Aware Shelf, 4-Tab Settings, History & QuickAccess ---- */
int32_t bloodsnap_mac_collage_window_show(void);
void bloodsnap_mac_collage_layout(int64_t revision, uint32_t w, uint32_t h, const int32_t *cells, uint64_t count);
void bloodsnap_mac_history_configure(uint32_t limit);
int32_t bloodsnap_mac_history_add(const uint8_t *image, uint64_t length);
void bloodsnap_mac_history_shutdown(void);
#ifdef __OBJC__
@class NSMenu;
void bloodsnap_mac_history_menu(NSMenu *menu);
#endif
void bloodsnap_mac_collage_window_close(void);

int32_t bloodsnap_mac_shelf_show(void);
int32_t bloodsnap_mac_shelf_add_text(const uint8_t *text, uint64_t length);
void bloodsnap_mac_shelf_close(void);

int32_t bloodsnap_mac_settings_window_show(const uint8_t *config_json, uint64_t config_len);
void bloodsnap_mac_settings_window_saved(const uint8_t *config_json, uint64_t config_len);
void bloodsnap_mac_settings_window_close(void);
int32_t bloodsnap_mac_system_language(void);
void bloodsnap_mac_settings_apply(const uint8_t *config_json, uint64_t config_len);
bool bloodsnap_mac_save_as_jpeg(void);
double bloodsnap_mac_jpeg_quality(void);
bool bloodsnap_mac_show_thumbnail(void);
bool bloodsnap_mac_copy_after_save(void);

int32_t bloodsnap_mac_history_window_show(void);
void bloodsnap_mac_history_window_close(void);

int32_t bloodsnap_mac_quick_access_show(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    const uint8_t *title_utf8,
    uint64_t title_len
);
void bloodsnap_mac_quick_access_close(void);

/* ---- Smart Clipboard Lazy Promise, Login Item, HotKey Conflict Scan & Diagnostics ---- */
int32_t bloodsnap_mac_clipboard_write_smart(
    const uint8_t *png,
    uint64_t png_len,
    const uint8_t *file_path,
    uint64_t file_path_len,
    int32_t mode
);
int32_t bloodsnap_mac_login_item_get(void);
int32_t bloodsnap_mac_login_item_set(int32_t enabled);
int32_t bloodsnap_mac_system_hotkey_conflicts(
    uint32_t keycode,
    uint32_t modifiers,
    uint64_t *out_token,
    uint64_t *out_len
);
int32_t bloodsnap_mac_os_build_version(uint64_t *out_token, uint64_t *out_len);
void bloodsnap_mac_reclaim_memory(void);

/* ---- Guided macOS Permission Wizard, Status Probes, Requests & Relaunch ---- */
int32_t bloodsnap_mac_permission_status(int32_t kind);
int32_t bloodsnap_mac_permission_request(int32_t kind);
int32_t bloodsnap_mac_permission_guide_show(
    int32_t focus_kind,
    const uint8_t *lang_tag,
    uint64_t lang_len
);
void bloodsnap_mac_permission_guide_close(void);
int32_t bloodsnap_mac_relaunch_app(void);

/* Offscreen UI truncation / retain-cycle / LiveText-alignment / a11y audit (--debug-render) */
int32_t bloodsnap_mac_debug_render_audit(
    const uint8_t *out_dir,
    uint64_t out_dir_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
);

#ifdef __cplusplus
}
#endif

#endif /* BLOODSNAP_MAC_BRIDGE_WINDOWS_H */

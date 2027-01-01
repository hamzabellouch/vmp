#ifndef VMP_SHADER_RENDERER_H
#define VMP_SHADER_RENDERER_H

#include <iostream>
#include <vector>
#include <string>
#include <unordered_map>
#include "gl_win_loader.h"
#include "video_renderer_interface.h"

struct FolderMediaItem {
    std::string filepath;
    std::string filename;
    std::string folder_name;
    std::string size_str;
    std::string date_str;
    std::string duration_str;
    double duration_sec = 0.0;
    GLuint thumb_tex = 0;
    int thumb_w = 0;
    int thumb_h = 0;
};

struct GalleryGeometry {
    int num_cols = 5;
    int num_rows = 0;
    float pad_x = 24.0f;
    float gap_x = 18.0f;
    float gap_y = 20.0f;
    float card_w = 0.0f;
    float card_h = 0.0f;
    float inner_pad = 7.0f;
    float thumb_w = 0.0f;
    float thumb_h = 0.0f;
    float text_h = 64.0f;
    float header_y = 0.0f;
    float header_h = 56.0f;
    float grid_top = 0.0f;
    float total_content_h = 0.0f;
    float view_height = 0.0f;
    float max_scroll_y = 0.0f;
    float sbar_x = 0.0f;
    float sbar_w = 8.0f;
    float sbar_track_y = 0.0f;
    float sbar_track_h = 0.0f;
    float thumb_h_bar = 0.0f;
    float thumb_y_bar = 0.0f;
};

struct WelcomeGeometry {
    float scale = 1.0f;
    float header_y = 0.0f;
    float header_h = 0.0f;
    float center_x = 0.0f;
    float center_y = 0.0f;
    float outer_ring_r = 0.0f;
    float inner_ring_r = 0.0f;
    float dock_x = 0.0f;
    float dock_y = 0.0f;
    float dock_w = 0.0f;
    float dock_h = 0.0f;
    float btn_open_x = 0.0f;
    float btn_open_w = 0.0f;
    float btn_folder_x = 0.0f;
    float btn_folder_w = 0.0f;
    float btn_videos_x = 0.0f;
    float btn_videos_w = 0.0f;
    float btn_y = 0.0f;
    float btn_h = 0.0f;
};

struct PlaylistChannel {
    std::string name;
    std::string url;
    std::string group;
};

enum class VlcMenuAction {
    NONE = 0,
    MEDIA_OPEN_FILE,
    MEDIA_OPEN_URL,
    MEDIA_OPEN_FOLDER,
    MEDIA_QUIT,
    PLAYBACK_TOGGLE_PAUSE,
    PLAYBACK_FORWARD,
    PLAYBACK_REWIND,
    AUDIO_VOL_UP,
    AUDIO_VOL_DOWN,
    AUDIO_MUTE,
    VIDEO_FULLSCREEN,
    VIDEO_ASPECT_RATIO,
    SUBTITLE_TOGGLE,
    SUBTITLE_DELAY_MINUS,
    SUBTITLE_DELAY_PLUS,
    TOOLS_STATS,
    VIEW_GALLERY,
    HELP_CHECK_UPDATES,
    HELP_ABOUT
};

struct VlcMenuItem {
    std::string label;
    std::string shortcut;
    VlcMenuAction action = VlcMenuAction::NONE;
};

struct VlcMenuCategory {
    std::string title;
    std::vector<VlcMenuItem> items;
    float x = 0.0f;
    float width = 0.0f;
};

class ShaderRenderer : public IVideoRenderer {
public:
    enum class RenderMode {
        FIT,
        PIXEL_PERFECT,
        STRETCH
    };

    enum class AspectRatioMode {
        AUTO,       // Original Aspect Ratio (from video metadata)
        RATIO_16_9, // 16:9 Widescreen
        RATIO_4_3,  // 4:3 Classic TV
        RATIO_21_9, // 21:9 Ultrawide / CinemaScope
        RATIO_1_1,  // 1:1 Square
        RATIO_FILL  // Fill window frame
    };

    ShaderRenderer();
    ~ShaderRenderer() override;

    bool init_gl_shaders();
    void upload_yuv_frame(uint8_t* y_plane, uint8_t* u_plane, uint8_t* v_plane,
                          int y_stride, int u_stride, int v_stride,
                          int width, int height) override;
    void upload_nv12_frame(uint8_t* y_plane, uint8_t* uv_plane,
                           int y_stride, int uv_stride,
                           int width, int height) override;
    void upload_p010_frame(uint8_t* y_plane, uint8_t* uv_plane,
                           int y_stride, int uv_stride,
                           int width, int height) override;
    void upload_yuv10_frame(uint8_t* y_plane, uint8_t* u_plane, uint8_t* v_plane,
                            int y_stride, int u_stride, int v_stride,
                            int width, int height) override;
    void upload_rgb_frame(uint8_t* rgb_data, int width, int height) override;
    void upload_thumbnail_frame(const uint8_t* rgb_data, int width, int height);
    
    // Zoom and Pan transformations
    void set_transform(float zoom, float pan_x, float pan_y);
    void set_hdr_tone_mapping(bool enable) { hdr_enabled = enable; }
    void set_sharpness_filter(bool enable) { sharpness_enabled = enable; }
    bool is_sharpness_filter_enabled() const { return sharpness_enabled; }
    void set_sharpness_strength(float strength) { sharpness_strength = strength; }
    float get_sharpness_strength() const { return sharpness_strength; }
    void set_render_mode(RenderMode mode) { render_mode = mode; }
    RenderMode get_render_mode() const { return render_mode; }
    void set_aspect_ratio_mode(AspectRatioMode mode) { aspect_ratio_mode = mode; }
    AspectRatioMode get_aspect_ratio_mode() const { return aspect_ratio_mode; }
    std::string get_aspect_ratio_name() const {
        switch (aspect_ratio_mode) {
            case AspectRatioMode::AUTO: return "Auto (Original)";
            case AspectRatioMode::RATIO_16_9: return "16:9";
            case AspectRatioMode::RATIO_4_3: return "4:3";
            case AspectRatioMode::RATIO_21_9: return "21:9 (Ultrawide)";
            case AspectRatioMode::RATIO_1_1: return "1:1";
            case AspectRatioMode::RATIO_FILL: return "Fill (Stretch)";
            default: return "Auto";
        }
    }
    
    // GPU Color Grading
    void set_brightness(float b) { brightness = std::max(-0.5f, std::min(0.5f, b)); }
    float get_brightness() const { return brightness; }
    void set_contrast(float c) { contrast = std::max(0.2f, std::min(3.0f, c)); }
    float get_contrast() const { return contrast; }
    void set_saturation(float s) { saturation = std::max(0.0f, std::min(3.0f, s)); }
    float get_saturation() const { return saturation; }
    void reset_color_grading() { brightness = 0.0f; contrast = 1.0f; saturation = 1.0f; }

    static bool save_framebuffer_screenshot(int width, int height, const std::string& filepath);
    
    void clear_video_frame();
    bool has_frame() const { return has_video_frame; }

    void render(int window_width, int window_height, bool menu_bar_visible = true) override;
    void render_ui_overlay(int window_width, int window_height, double current_sec, double total_sec, 
                           bool is_paused, bool is_fullscreen, float ui_alpha, double mouse_x, double mouse_y, 
                           bool is_scrubbing, bool show_stats, const std::string& video_name, 
                           const std::string& video_size, const std::string& video_date, 
                           const std::string& video_resolution, const std::string& codec_name, 
                           double fps, const std::string& hw_status, const std::string& active_subtitle,
                           const std::string& osd_notification, bool show_back_btn = true,
                           bool show_playlist_btn = true, bool is_playlist_open = false,
                           bool show_quality_btn = false, const std::string& quality_label = "Auto",
                           bool is_quality_menu_open = false);
    static bool hit_test_playlist_button(int window_width, int window_height, double mouse_x, double mouse_y, bool show_quality_btn = false);
    static bool hit_test_quality_button(int window_width, int window_height, double mouse_x, double mouse_y);
    void render_quality_menu(int window_width, int window_height, double mouse_x, double mouse_y,
                            const std::vector<std::string>& options, int selected_idx);
    static int hit_test_quality_menu(int window_width, int window_height, double mouse_x, double mouse_y,
                                    size_t options_count);
    static bool is_mouse_inside_quality_menu(int window_width, int window_height, double mouse_x, double mouse_y,
                                            size_t options_count);
    static WelcomeGeometry get_welcome_geometry(int window_width, int window_height, bool is_fullscreen = false);
    static int hit_test_welcome_screen(int window_width, int window_height, double mouse_x, double mouse_y, bool is_fullscreen = false);
    void render_welcome_screen(int window_width, int window_height, double mouse_x, double mouse_y,
                               bool is_fullscreen = false, const std::string& hw_label = "",
                               float dock_pill_pos = 0.0f, float dock_hover_boost = 0.0f);
    static GalleryGeometry get_gallery_geometry(int window_width, int window_height, size_t item_count, float scroll_y, bool is_fullscreen = false);
    void render_folder_gallery(int window_width, int window_height, double mouse_x, double mouse_y,
                               const std::string& folder_path, const std::vector<FolderMediaItem>& items,
                               float scroll_y, bool is_fullscreen = false, bool is_dragging_scrollbar = false);
    static GLuint create_rgb_texture(const uint8_t* rgb_data, int width, int height);
    float get_text_width(const std::string& text, float font_size);

#ifdef _WIN32
    static inline float kMenuBarHeight = 38.0f;
    static inline float kMenuItemHeight = 34.0f;
    static inline float kDropdownWidth = 300.0f;
    static inline float kContextCardWidth = 200.0f;
    static inline float kMenuUiScale = 1.0f;
#else
    static inline float kMenuBarHeight = 32.0f;
    static inline float kMenuItemHeight = 30.0f;
    static inline float kDropdownWidth = 280.0f;
    static inline float kContextCardWidth = 185.0f;
    static inline float kMenuUiScale = 1.0f;
#endif
    static void set_menu_dpi_scale(float scale);

    void render_vlc_menu_bar(int window_width, int window_height, double mouse_x, double mouse_y,
                            int active_menu_idx, float menu_alpha = 1.0f);
    void render_vlc_dropdown(int window_width, int window_height, double mouse_x, double mouse_y,
                            int menu_idx, float custom_x = -1.0f, float custom_y = -1.0f);
    int hit_test_vlc_menu_bar(int window_width, int window_height, double mouse_x, double mouse_y);
    VlcMenuAction hit_test_vlc_dropdown(int window_width, int window_height, double mouse_x, double mouse_y,
                                        int menu_idx, float custom_x = -1.0f, float custom_y = -1.0f);
    bool is_mouse_inside_dropdown(int window_width, int window_height, double mouse_x, double mouse_y,
                                  int menu_idx, float custom_x = -1.0f, float custom_y = -1.0f);

    void render_vlc_context_menu(int window_width, int window_height, double mouse_x, double mouse_y,
                                float ctx_x, float ctx_y, int active_submenu_idx);
    int hit_test_vlc_context_menu_category(int window_width, int window_height, double mouse_x, double mouse_y,
                                          float ctx_x, float ctx_y);
    bool is_mouse_inside_context_menu(int window_width, int window_height, double mouse_x, double mouse_y,
                                     float ctx_x, float ctx_y, int active_submenu_idx);

    void render_about_dialog(int window_width, int window_height, double mouse_x, double mouse_y);
    int hit_test_about_dialog(int window_width, int window_height, double mouse_x, double mouse_y);

    void render_network_dialog(int window_width, int window_height, double mouse_x, double mouse_y,
                               const std::string& input_url, bool is_input_focused,
                               bool show_more_options, double time_now);
    int hit_test_network_dialog(int window_width, int window_height, double mouse_x, double mouse_y);

    void render_playlist_panel(int window_width, int window_height, double mouse_x, double mouse_y,
                               const std::vector<PlaylistChannel>& channels, int active_channel_idx,
                               float scroll_y, const std::string& filter_query, bool is_search_focused,
                               bool is_fullscreen);
    int hit_test_playlist_panel(int window_width, int window_height, double mouse_x, double mouse_y,
                                const std::vector<PlaylistChannel>& channels, float scroll_y,
                                bool is_fullscreen, const std::string& filter_query = "");

private:
    std::vector<VlcMenuCategory> vlc_menus;
    void init_vlc_menus();
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint shader_program = 0;
    
    GLuint ui_shader_program = 0;
    GLuint ui_vao = 0;
    GLuint ui_vbo = 0;

    // Cached video shader uniform locations
    GLint loc_vid_scale = -1;
    GLint loc_vid_zoom = -1;
    GLint loc_vid_pan = -1;
    GLint loc_vid_format_mode = -1;
    GLint loc_vid_enable_hdr = -1;
    GLint loc_vid_enable_sharpness = -1;
    GLint loc_vid_sharpness_strength = -1;
    GLint loc_vid_tex_size = -1;
    GLint loc_vid_brightness = -1;
    GLint loc_vid_contrast = -1;
    GLint loc_vid_saturation = -1;
    GLint loc_vid_tex_y = -1;
    GLint loc_vid_tex_u = -1;
    GLint loc_vid_tex_v = -1;
    GLint loc_vid_tex_uv = -1;

    // Cached UI shader uniform locations
    GLint loc_ui_screen_size = -1;
    GLint loc_ui_tex = -1;
    GLint loc_ui_use_tex = -1;
    GLint loc_ui_is_circle = -1;
    GLint loc_ui_is_ring = -1;
    GLint loc_ui_is_radial_glow = -1;
    GLint loc_ui_is_rounded_rect = -1;
    GLint loc_ui_rect_size = -1;
    GLint loc_ui_radius = -1;
    GLint loc_ui_ring_thickness = -1;
    GLint loc_ui_glow_falloff = -1;
    GLint loc_ui_color = -1;
    GLint loc_ui_alpha = -1;

    GLuint tex_icon_play = 0;
    GLuint tex_icon_pause = 0;
    GLuint tex_icon_replay5 = 0;
    GLuint tex_icon_forward5 = 0;
    GLuint tex_icon_fullscreen = 0;
    GLuint tex_icon_fullscreen_exit = 0;
    GLuint tex_icon_indicator = 0;
    GLuint tex_icon_stats = 0;
    GLuint tex_icon_arrow_back = 0;
    GLuint tex_icon_app = 0;

    struct GlyphTexture {
        GLuint texture = 0;
        int width = 0;
        int height = 0;
        int bearing_x = 0;
        int bearing_y = 0;
        float advance = 0.0f;
    };

    void* ft_library = nullptr;
    void* ft_face = nullptr;
    void* ft_fallback_face = nullptr;
#ifdef _WIN32
    std::vector<uint8_t> fallback_font_data;
#endif
    bool font_initialized = false;
    std::unordered_map<uint64_t, GlyphTexture> glyph_cache;

    bool init_font_engine();
    void cleanup_font_engine();
    const GlyphTexture* get_glyph(uint32_t codepoint, int font_size);
    void draw_ui_text(const std::string& text, float x, float y, float font_size, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h);
    
    GLuint y_texture = 0;
    GLuint u_texture = 0;
    GLuint v_texture = 0;
    GLuint uv_texture = 0;
    GLuint thumbnail_texture = 0;
    bool has_thumbnail_texture = false;
    bool has_video_frame = false;
    int thumbnail_width = 160;
    int thumbnail_height = 90;
    
    int current_width = 0;
    int current_height = 0;
    int allocated_width = 0;
    int allocated_height = 0;
    int format_mode = 0; // 0: YUV420P, 1: NV12, 2: RGB
    int allocated_format = -1;
    bool hdr_enabled = false;
    bool sharpness_enabled = false; // Default OFF for maximum 4K/60FPS/120FPS GPU fillrate
    float sharpness_strength = 0.65f;
    float brightness = 0.0f;
    float contrast = 1.0f;
    float saturation = 1.0f;
    RenderMode render_mode = RenderMode::FIT;
    AspectRatioMode aspect_ratio_mode = AspectRatioMode::AUTO;

    float zoom_scale = 1.0f;
    float pan_offset_x = 0.0f;
    float pan_offset_y = 0.0f;

    GLuint compile_shader(GLenum type, const char* source);
    void draw_ui_rect(float x, float y, float w, float h, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h);
    void draw_ui_rounded_rect(float x, float y, float w, float h, float radius, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h);
    void draw_ui_circle(float cx, float cy, float radius, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h);
    void draw_ui_ring(float cx, float cy, float radius, float thickness, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h);
    void draw_ui_radial_glow(float cx, float cy, float radius, float falloff, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h);
    void draw_ui_icon(GLuint tex, float x, float y, float w, float h, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h);
    void draw_ui_rounded_icon(GLuint tex, float x, float y, float w, float h, float radius, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h);
    void draw_ui_string(const std::string& text, float x, float y, float char_w, float char_h, float r, float g, float b, float a, float ui_alpha, int win_w, int win_h);
};

#endif // VMP_SHADER_RENDERER_H

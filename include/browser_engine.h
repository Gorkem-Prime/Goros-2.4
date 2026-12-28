#ifndef GOROS_BROWSER_ENGINE_H
#define GOROS_BROWSER_ENGINE_H

#include "types.h"

/*
 * GOROS 2.4 - Tam Tarayici Motoru (Freestanding C11)
 *   2. HTML & CSS Ayristirma  -> DOM Agaci + CSSOM + <script> Havuzu
 *   2.5. JS Calisma Zamani    -> DOM / Shadow DOM / CustomElements / Promise / fetch / JSON
 *   3. Stil Eslestirme        -> Render Tree (display:none & <head> haric, Shadow DOM dahil)
 *   4. Yerlesim Hesaplama     -> Layout / Reflow (Box Model + Block/Inline + Flexbox)
 *   5. Boyama (Rasterization) -> GOROS Framebuffer 2D Cizim
 */

#define BE_MAX_DOM_NODES    6144
#define BE_MAX_RENDER_NODES 6144
#define BE_MAX_CSS_RULES    1024
#define BE_MAX_LINKS        512
#define BE_TEXT_POOL_SIZE   393216
#define BE_SCRIPT_POOL_SIZE 524288
#define BE_MAX_SCRIPTS      128
#define BE_URL_MAX          256
#define BE_TITLE_MAX        96

typedef enum
{
    BE_NODE_DOCUMENT = 0,
    BE_NODE_ELEMENT  = 1,
    BE_NODE_TEXT     = 2
} be_node_type_t;

typedef enum
{
    BE_DISPLAY_BLOCK       = 0,
    BE_DISPLAY_INLINE      = 1,
    BE_DISPLAY_NONE        = 2,
    BE_DISPLAY_FLEX        = 3,
    BE_DISPLAY_INLINE_FLEX = 4,
    BE_DISPLAY_GRID        = 5
} be_display_t;

typedef enum
{
    BE_POS_STATIC   = 0,
    BE_POS_RELATIVE = 1,
    BE_POS_ABSOLUTE = 2,
    BE_POS_FIXED    = 3
} be_position_t;

typedef enum
{
    BE_FLEX_ROW         = 0,
    BE_FLEX_COL         = 1,
    BE_FLEX_ROW_REVERSE = 2,
    BE_FLEX_COL_REVERSE = 3
} be_flex_dir_t;

typedef enum
{
    BE_JUSTIFY_START   = 0,
    BE_JUSTIFY_CENTER  = 1,
    BE_JUSTIFY_END     = 2,
    BE_JUSTIFY_BETWEEN = 3,
    BE_JUSTIFY_AROUND  = 4
} be_justify_t;

typedef enum
{
    BE_ALIGN_STRETCH = 0,
    BE_ALIGN_START   = 1,
    BE_ALIGN_CENTER  = 2,
    BE_ALIGN_END     = 3
} be_align_t;

/* fetch(url) geri cagri tipi: 0 = basarili, <0 = hata */
typedef int (*be_fetch_cb_t)(void* user, const char* url,
                             char* out_buf, size_t out_size, int* out_status);

/* ==================== Stage 2A: DOM Node ==================== */
typedef struct be_node
{
    uint8_t  type;          /* be_node_type_t */
    char     tag[16];       /* kucuk harf etiket adi */
    char     id[32];
    char     cls[64];
    char     href[BE_URL_MAX];
    char     src[BE_URL_MAX];
    char     action[BE_URL_MAX];
    char     name[32];
    char     placeholder[64];
    char     method[8];
    char     target[16];
    char     title_attr[64];
    char     alt[64];
    char     val[64];
    char     style_attr[192];
    char     input_type[16];
    uint8_t  is_open;       /* <details open> / <dialog open> */
    int32_t  text_off;      /* text_pool icindeki ofset (BE_NODE_TEXT icin) */
    uint16_t text_len;
    uint16_t attr_w;        /* HTML width="" */
    uint16_t attr_h;        /* HTML height="" */
    int32_t  parent;        /* -1 = kok */
    int32_t  first_child;   /* -1 = yok */
    int32_t  last_child;    /* -1 = yok */
    int32_t  next_sibling;  /* -1 = yok */
    int32_t  shadow_root;   /* -1 = Shadow DOM yok */
} be_node_t;

/* ==================== Stage 2B: CSSOM Rule ==================== */
typedef struct be_css_rule
{
    char     selector[36];  /* tag, .class, #id veya tag.class */
    uint16_t specificity;   /* #id=100, .class=10, tag=1 */
    uint8_t  display;       /* be_display_t */
    uint8_t  has_display;
    uint32_t color;
    uint32_t bg_color;
    uint32_t border_color;
    uint8_t  has_color;
    uint8_t  has_bg;
    uint8_t  has_border;
    int16_t  border_w;
    int16_t  margin_t, margin_r, margin_b, margin_l;
    uint8_t  has_margin;
    int16_t  pad_t, pad_r, pad_b, pad_l;
    uint8_t  has_pad;
    int16_t  width_px;
    int16_t  height_px;
    uint8_t  font_scale;    /* 1, 2, 3 */
    uint8_t  has_scale;
    uint8_t  bold;
    uint8_t  italic;
    uint8_t  underline;
    uint8_t  strike;
    uint8_t  text_align;    /* 0=left, 1=center, 2=right */
    uint8_t  has_align;
    /* Flexbox */
    uint8_t  flex_dir;
    uint8_t  has_flex_dir;
    uint8_t  justify;
    uint8_t  has_justify;
    uint8_t  align_items;
    uint8_t  has_align_items;
    uint8_t  flex_wrap;
    uint8_t  has_flex_wrap;
    uint8_t  flex_grow;
    uint8_t  has_flex_grow;
    int16_t  gap;
    uint8_t  has_gap;
    /* Modern HTML5 / CSS3 */
    int16_t  border_radius;
    uint8_t  has_radius;
    uint8_t  border_none;
    uint8_t  margin_auto_x;
    int16_t  max_width_px;
    int16_t  min_height_px;
    uint8_t  width_pct;
    uint32_t bg_color2;
    uint8_t  has_bg_grad;
    /* Phase 2: Position & Grid */
    uint8_t  position;
    uint8_t  has_pos;
    int16_t  pos_top, pos_left, pos_right, pos_bottom;
    uint8_t  has_top, has_left, has_right, has_bottom;
    int16_t  z_index;
    uint8_t  has_z;
    uint8_t  grid_cols;
    uint8_t  has_grid_cols;
} be_css_rule_t;

/* ==================== Stage 3: Computed Style ==================== */
typedef struct be_computed_style
{
    uint8_t  display;       /* be_display_t */
    uint32_t color;
    uint32_t bg_color;
    uint32_t bg_color2;
    uint8_t  has_bg_grad;
    uint32_t border_color;
    uint8_t  has_bg;
    uint8_t  has_border;
    int16_t  border_w;
    int16_t  border_radius;
    int16_t  margin_t, margin_r, margin_b, margin_l;
    uint8_t  margin_auto_x;
    int16_t  pad_t, pad_r, pad_b, pad_l;
    int16_t  width_px;
    int16_t  height_px;
    int16_t  max_width_px;
    int16_t  min_height_px;
    uint8_t  width_pct;
    uint8_t  font_scale;    /* 1, 2, 3 */
    uint8_t  bold;
    uint8_t  italic;
    uint8_t  underline;
    uint8_t  strike;
    uint8_t  text_align;    /* 0=left, 1=center, 2=right */
    int16_t  link_idx;      /* -1 = baglanti degil */
    uint8_t  is_list_item;
    uint8_t  is_list_ol;
    int16_t  list_num;
    /* Flexbox */
    uint8_t  flex_dir;
    uint8_t  justify;
    uint8_t  align_items;
    uint8_t  flex_wrap;
    uint8_t  flex_grow;
    int16_t  gap;
    /* Phase 2: Position & Grid */
    uint8_t  position;
    int16_t  pos_top, pos_left, pos_right, pos_bottom;
    uint8_t  has_top, has_left, has_right, has_bottom;
    int16_t  z_index;
    uint8_t  grid_cols;
} be_computed_style_t;

/* ==================== Stage 3+4: Render Tree Node ==================== */
typedef struct be_render_node
{
    int32_t             dom_idx;       /* Bagli oldugu DOM dugumu */
    be_computed_style_t style;
    /* Layout / Reflow koordinatlari (Box Model + Flexbox) */
    int32_t             x, y;          /* Border-box sol ust */
    int32_t             w, h;          /* Border-box boyut */
    int32_t             content_x, content_y;
    int32_t             content_w, content_h;
    int32_t             parent;
    int32_t             first_child;
    int32_t             last_child;
    int32_t             next_sibling;
} be_render_node_t;

/* ==================== Engine State ==================== */
typedef struct be_engine
{
    /* Stage 2A: DOM Arena */
    be_node_t        dom[BE_MAX_DOM_NODES];
    int32_t          dom_count;
    char             text_pool[BE_TEXT_POOL_SIZE];
    uint32_t         text_pool_used;
    char             title[BE_TITLE_MAX];

    /* Stage 2B: CSSOM */
    be_css_rule_t    css_rules[BE_MAX_CSS_RULES];
    int32_t          css_rule_count;

    /* CSS Custom Properties (:root --var) */
    struct
    {
        char name[32];
        char value[64];
    } css_vars[64];
    int32_t          css_var_count;

    /* Stage 2C: <script> Havuzu */
    char             script_pool[BE_SCRIPT_POOL_SIZE];
    uint32_t         script_pool_used;
    int32_t          script_offsets[BE_MAX_SCRIPTS];
    uint32_t         script_lens[BE_MAX_SCRIPTS];
    int32_t          script_count;

    /* Stage 3 & 4: Render Tree Arena */
    be_render_node_t render[BE_MAX_RENDER_NODES];
    int32_t          render_count;
    int32_t          render_root;

    /* Link tablosu */
    char             links[BE_MAX_LINKS][BE_URL_MAX];
    int32_t          link_count;

    /* JS Calisma Zamani Hook & Istatistikler */
    uint8_t          js_enabled;
    be_fetch_cb_t    fetch_cb;
    void*            fetch_user;
    int32_t          js_scripts_run;
    int32_t          js_errors;
    int32_t          shadow_roots;
    int32_t          custom_elements_count;

    /* Sayfa ozet bilgisi */
    uint32_t         page_bg;
    int32_t          content_height;
    int32_t          viewport_w;

    /* Form etkilesimi */
    int32_t          focused_input_dom; /* -1 = odakli <input> yok */

    /* Gercek gorsel onbellegi (BMP / PPM P6) */
    struct
    {
        char      src[BE_URL_MAX];
        uint16_t  width;
        uint16_t  height;
        uint32_t* pixels;
        uint8_t   used;
    } images[16];
    int32_t          image_count;

    /* Pop-up / Alert / Confirm / Dialog */
    struct
    {
        uint8_t   active;
        uint8_t   type;      /* be_popup_type_t */
        char      title[48];
        char      message[256];
        char      input[96];
    } popup;
} be_engine_t;

typedef enum
{
    BE_POPUP_NONE    = 0,
    BE_POPUP_ALERT   = 1,
    BE_POPUP_CONFIRM = 2,
    BE_POPUP_PROMPT  = 3,
    BE_POPUP_DIALOG  = 4
} be_popup_type_t;

typedef enum
{
    BE_HIT_NONE    = 0,
    BE_HIT_LINK    = 1,
    BE_HIT_INPUT   = 2,
    BE_HIT_BUTTON  = 3,
    BE_HIT_DETAILS = 4
} be_hit_type_t;

/* Public API */
be_engine_t*  be_engine_create(void);
void          be_engine_destroy(be_engine_t* eng);
void          be_engine_reset(be_engine_t* eng);

/* Stage 2 */
void          be_parse_css(be_engine_t* eng, const char* css, size_t len);
void          be_parse_html(be_engine_t* eng, const char* html);
int           be_add_external_script(be_engine_t* eng, const char* js, size_t len);

/* Stage 2.5 (DOM Manipulation API for JS Runtime) */
int32_t       be_dom_create_element(be_engine_t* eng, const char* tag);
int32_t       be_dom_create_text(be_engine_t* eng, const char* text);
void          be_dom_append_child(be_engine_t* eng, int32_t parent_idx, int32_t child_idx);
void          be_dom_set_text(be_engine_t* eng, int32_t node_idx, const char* text);
int32_t       be_dom_attach_shadow(be_engine_t* eng, int32_t host_idx);
int32_t       be_dom_find_by_id(const be_engine_t* eng, const char* id);
int32_t       be_dom_find_by_selector(const be_engine_t* eng, const char* sel);

/* Stage 3 */
void          be_build_render_tree(be_engine_t* eng);

/* Stage 4 */
void          be_layout(be_engine_t* eng, int32_t viewport_w);

/* Stage 5 */
void          be_paint(const be_engine_t* eng,
                       int32_t vp_x, int32_t vp_y, uint32_t vp_w, uint32_t vp_h,
                       int32_t scroll_y, const char* search_query);

/* Gorsel (BMP/PPM) & Pop-up Destegi */
int           be_register_image(be_engine_t* eng, const char* src,
                                const uint8_t* raw, size_t raw_len);
void          be_popup_show(be_engine_t* eng, be_popup_type_t type,
                            const char* title, const char* message);
int           be_popup_click(be_engine_t* eng,
                             int32_t vp_x, int32_t vp_y, uint32_t vp_w, uint32_t vp_h,
                             int32_t click_x, int32_t click_y);
int           be_popup_key(be_engine_t* eng, char key);
int           be_toggle_details(be_engine_t* eng, int32_t dom_idx);

/* Yardimcilar & Etkilesim (Hit-Test, Input, Form Submit) */
int           be_run_pipeline(be_engine_t* eng, const char* html,
                              const char* external_css, int32_t viewport_w);
int           be_hit_test_link(const be_engine_t* eng, int32_t doc_x, int32_t doc_y);
be_hit_type_t be_hit_test(const be_engine_t* eng, int32_t doc_x, int32_t doc_y, int32_t* out_idx);
void          be_input_focus(be_engine_t* eng, int32_t dom_idx);
int           be_input_key(be_engine_t* eng, char key);
int           be_build_form_submit_url(const be_engine_t* eng, int32_t trigger_dom_idx,
                                       const char* base_url, char* out_url, size_t out_size);

#endif /* GOROS_BROWSER_ENGINE_H */

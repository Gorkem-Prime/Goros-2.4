#include "kernel.h"
#include "browser_js.h"

/*
 * GOROS 2.4 - Freestanding JavaScript Calisma Zamani + Web API
 * FPU/SSE kullanmaz (int64_t). -Wall -Wextra -std=gnu11 uyumlu.
 */

#define JS_MAX_VARS      256
#define JS_MAX_OBJS      256
#define JS_MAX_PROPS     16
#define JS_MAX_ARRS      128
#define JS_MAX_ARR_LEN   64
#define JS_MAX_FUNCS     64
#define JS_MAX_PROMISES  64
#define JS_MAX_MICROTASKS 64
#define JS_MAX_CUST_EL   32
#define JS_MAX_STR_POOL  65536
#define JS_MAX_STEPS     180000
#define JS_MAX_DEPTH     40
#define JS_NAME_LEN      32
#define JS_FETCH_BUF     16384

typedef enum
{
    JS_UNDEF = 0,
    JS_NULL,
    JS_BOOL,
    JS_NUM,
    JS_STR,
    JS_OBJ,
    JS_ARR,
    JS_FUNC,
    JS_NATIVE,
    JS_NODE,
    JS_PROMISE
} js_type_t;

typedef struct
{
    uint8_t  type;
    int64_t  num;     /* BOOL/NUM/OBJ_ID/ARR_ID/FUNC_ID/NATIVE_ID/NODE_IDX/PROMISE_ID */
    uint32_t str_off; /* JS_STR -> str_pool ofseti */
    uint32_t str_len;
} js_val_t;

typedef struct
{
    char     key[JS_NAME_LEN];
    js_val_t val;
    uint8_t  used;
} js_prop_t;

typedef struct
{
    js_prop_t props[JS_MAX_PROPS];
    int32_t   count;
    uint8_t   used;
} js_obj_t;

typedef struct
{
    js_val_t items[JS_MAX_ARR_LEN];
    int32_t  len;
    uint8_t  used;
} js_arr_t;

typedef struct
{
    char     name[JS_NAME_LEN];
    char     params[4][JS_NAME_LEN];
    int32_t  param_count;
    const char* body_start;
    uint32_t body_len;
    uint8_t  is_arrow;
    uint8_t  used;
} js_func_t;

typedef struct
{
    char     name[JS_NAME_LEN];
    js_val_t val;
    int32_t  scope;
    uint8_t  used;
} js_var_t;

typedef struct
{
    uint8_t  state; /* 0=pending, 1=fulfilled, 2=rejected */
    js_val_t result;
    int32_t  then_fn;   /* -1 = yok */
    int32_t  catch_fn;  /* -1 = yok */
    int32_t  next_prom; /* -1 = yok */
    uint8_t  used;
} js_promise_t;

typedef struct
{
    int32_t  fn_idx;
    js_val_t arg;
    int32_t  next_prom;
} js_microtask_t;

typedef struct
{
    char    tag[JS_NAME_LEN];
    int32_t ctor_fn;
} js_cust_el_t;

typedef enum
{
    JS_NAT_NONE = 0,
    JS_NAT_DOC_CREATE_ELEMENT,
    JS_NAT_DOC_CREATE_TEXT,
    JS_NAT_DOC_GET_BY_ID,
    JS_NAT_DOC_QUERY_SEL,
    JS_NAT_EL_APPEND_CHILD,
    JS_NAT_EL_SET_ATTR,
    JS_NAT_EL_GET_ATTR,
    JS_NAT_EL_ATTACH_SHADOW,
    JS_NAT_CUST_DEFINE,
    JS_NAT_CUST_GET,
    JS_NAT_PROM_RESOLVE,
    JS_NAT_PROM_REJECT,
    JS_NAT_PROM_THEN,
    JS_NAT_PROM_CATCH,
    JS_NAT_FETCH,
    JS_NAT_RESP_TEXT,
    JS_NAT_RESP_JSON,
    JS_NAT_JSON_PARSE,
    JS_NAT_CONSOLE_LOG,
    JS_NAT_ARR_PUSH
} js_native_id_t;

typedef enum
{
    TK_EOF = 0,
    TK_IDENT,
    TK_NUM,
    TK_STR,
    TK_SEMI, TK_COMMA, TK_DOT, TK_COLON, TK_QMARK,
    TK_LPAREN, TK_RPAREN, TK_LBRACE, TK_RBRACE, TK_LBRACK, TK_RBRACK,
    TK_PLUS, TK_MINUS, TK_STAR, TK_SLASH, TK_PERCENT,
    TK_EQ, TK_EQEQ, TK_EQEQEQ, TK_NEQ, TK_NEQEQ,
    TK_LT, TK_LE, TK_GT, TK_GE,
    TK_AND, TK_OR, TK_BANG,
    TK_PLUSEQ, TK_MINUSEQ, TK_ARROW
} js_tok_type_t;

typedef struct
{
    js_tok_type_t type;
    const char*   start;
    uint32_t      len;
    int64_t       num;
} js_tok_t;

typedef struct
{
    be_engine_t*   eng;
    char           str_pool[JS_MAX_STR_POOL];
    uint32_t       str_used;

    js_var_t       vars[JS_MAX_VARS];
    int32_t        var_count;
    int32_t        scope;

    js_obj_t       objs[JS_MAX_OBJS];
    int32_t        obj_count;

    js_arr_t       arrs[JS_MAX_ARRS];
    int32_t        arr_count;

    js_func_t      funcs[JS_MAX_FUNCS];
    int32_t        func_count;

    js_promise_t   proms[JS_MAX_PROMISES];
    int32_t        prom_count;

    js_microtask_t mtasks[JS_MAX_MICROTASKS];
    int32_t        mt_head;
    int32_t        mt_tail;

    js_cust_el_t   cust[JS_MAX_CUST_EL];
    int32_t        cust_count;

    /* Lexer / Parser durumu */
    const char*    src;
    const char*    end;
    const char*    pos;
    js_tok_t       cur;
    int32_t        steps;
    int32_t        depth;
    int32_t        had_error;
    int32_t        returning;
    int32_t        breaking;
    int32_t        continuing;
    js_val_t       ret_val;

    /* Global sabit nesneler */
    int32_t        obj_document;
    int32_t        obj_window;
    int32_t        obj_console;
    int32_t        obj_custom_el;
    int32_t        obj_promise;
    int32_t        obj_json;

    /* Gecici this dugumu (method cagrilari icin) */
    js_val_t       cur_this;
} js_vm_t;

/* ==================== Yardimci Fonksiyonlar ==================== */

static int js_is_alpha(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$';
}

static int js_is_digit(char c)
{
    return (c >= '0' && c <= '9');
}

static int js_is_alnum(char c)
{
    return js_is_alpha(c) || js_is_digit(c);
}

static int js_tolower(int c)
{
    return (c >= 'A' && c <= 'Z') ? (c + 32) : c;
}

static int js_eq_ci(const char* a, const char* b)
{
    while (*a && *b)
    {
        if (js_tolower((uint8_t)*a++) != js_tolower((uint8_t)*b++)) return 0;
    }
    return *a == *b;
}

static js_val_t js_undef(void) { js_val_t v; v.type = JS_UNDEF; v.num = 0; v.str_off = 0; v.str_len = 0; return v; }
static js_val_t js_null(void)  { js_val_t v; v.type = JS_NULL;  v.num = 0; v.str_off = 0; v.str_len = 0; return v; }
static js_val_t js_bool(int b) { js_val_t v; v.type = JS_BOOL;  v.num = b ? 1 : 0; v.str_off = 0; v.str_len = 0; return v; }
static js_val_t js_num(int64_t n) { js_val_t v; v.type = JS_NUM; v.num = n; v.str_off = 0; v.str_len = 0; return v; }
static js_val_t js_native(js_native_id_t id) { js_val_t v; v.type = JS_NATIVE; v.num = (int64_t)id; v.str_off = 0; v.str_len = 0; return v; }
static js_val_t js_node_val(int32_t idx) { js_val_t v; v.type = JS_NODE; v.num = idx; v.str_off = 0; v.str_len = 0; return v; }

static js_val_t js_str_copy(js_vm_t* vm, const char* s, uint32_t len)
{
    js_val_t v = js_undef();
    v.type = JS_STR;
    if (!s || len == 0) return v;
    if (vm->str_used + len + 1 >= JS_MAX_STR_POOL)
        len = (vm->str_used + 1 < JS_MAX_STR_POOL) ? (JS_MAX_STR_POOL - vm->str_used - 1) : 0;
    v.str_off = vm->str_used;
    v.str_len = len;
    if (len > 0) memcpy(vm->str_pool + vm->str_used, s, len);
    vm->str_pool[vm->str_used + len] = '\0';
    vm->str_used += len + 1;
    return v;
}

static js_val_t js_str_cstr(js_vm_t* vm, const char* s)
{
    return js_str_copy(vm, s ? s : "", s ? (uint32_t)strlen(s) : 0U);
}

static const char* js_val_cstr(const js_vm_t* vm, js_val_t v, char* tmp, size_t tmp_sz)
{
    if (v.type == JS_STR) return vm->str_pool + v.str_off;
    if (v.type == JS_NUM) { snprintf(tmp, tmp_sz, "%lld", (long long)v.num); return tmp; }
    if (v.type == JS_BOOL) return v.num ? "true" : "false";
    if (v.type == JS_NULL) return "null";
    if (v.type == JS_UNDEF) return "undefined";
    return "[object]";
}

static int js_truthy(const js_vm_t* vm, js_val_t v)
{
    if (v.type == JS_UNDEF || v.type == JS_NULL) return 0;
    if (v.type == JS_BOOL || v.type == JS_NUM) return v.num != 0;
    if (v.type == JS_STR) return v.str_len > 0;
    (void)vm;
    return 1;
}

static int js_equals(const js_vm_t* vm, js_val_t a, js_val_t b)
{
    if (a.type == JS_UNDEF && b.type == JS_NULL) return 1;
    if (a.type == JS_NULL && b.type == JS_UNDEF) return 1;
    if (a.type != b.type) return 0;
    if (a.type == JS_STR)
        return (a.str_len == b.str_len) &&
               (memcmp(vm->str_pool + a.str_off, vm->str_pool + b.str_off, a.str_len) == 0);
    return a.num == b.num;
}

static int32_t js_obj_new(js_vm_t* vm)
{
    if (vm->obj_count >= JS_MAX_OBJS) return -1;
    int32_t id = vm->obj_count++;
    memset(&vm->objs[id], 0, sizeof(js_obj_t));
    vm->objs[id].used = 1;
    return id;
}

static void js_obj_set(js_vm_t* vm, int32_t obj_id, const char* key, js_val_t val)
{
    if (obj_id < 0 || obj_id >= vm->obj_count) return;
    js_obj_t* o = &vm->objs[obj_id];
    for (int32_t i = 0; i < o->count; i++)
    {
        if (o->props[i].used && strcmp(o->props[i].key, key) == 0)
        {
            o->props[i].val = val;
            return;
        }
    }
    if (o->count >= JS_MAX_PROPS) return;
    js_prop_t* p = &o->props[o->count++];
    strncpy(p->key, key, JS_NAME_LEN - 1);
    p->key[JS_NAME_LEN - 1] = '\0';
    p->val = val;
    p->used = 1;
}

static js_val_t js_obj_get(const js_vm_t* vm, int32_t obj_id, const char* key)
{
    if (obj_id < 0 || obj_id >= vm->obj_count) return js_undef();
    const js_obj_t* o = &vm->objs[obj_id];
    for (int32_t i = 0; i < o->count; i++)
    {
        if (o->props[i].used && strcmp(o->props[i].key, key) == 0)
            return o->props[i].val;
    }
    return js_undef();
}

static int32_t js_arr_new(js_vm_t* vm)
{
    if (vm->arr_count >= JS_MAX_ARRS) return -1;
    int32_t id = vm->arr_count++;
    vm->arrs[id].len = 0;
    vm->arrs[id].used = 1;
    return id;
}

static void js_arr_push(js_vm_t* vm, int32_t arr_id, js_val_t val)
{
    if (arr_id < 0 || arr_id >= vm->arr_count) return;
    js_arr_t* a = &vm->arrs[arr_id];
    if (a->len < JS_MAX_ARR_LEN) a->items[a->len++] = val;
}

static js_val_t js_var_get(const js_vm_t* vm, const char* name)
{
    for (int32_t i = vm->var_count - 1; i >= 0; i--)
    {
        if (vm->vars[i].used && strcmp(vm->vars[i].name, name) == 0)
            return vm->vars[i].val;
    }
    return js_undef();
}

static void js_var_set(js_vm_t* vm, const char* name, js_val_t val, int force_local)
{
    if (!force_local)
    {
        for (int32_t i = vm->var_count - 1; i >= 0; i--)
        {
            if (vm->vars[i].used && strcmp(vm->vars[i].name, name) == 0)
            {
                vm->vars[i].val = val;
                return;
            }
        }
    }
    else
    {
        for (int32_t i = vm->var_count - 1; i >= 0; i--)
        {
            if (vm->vars[i].used && vm->vars[i].scope == vm->scope &&
                strcmp(vm->vars[i].name, name) == 0)
            {
                vm->vars[i].val = val;
                return;
            }
        }
    }
    if (vm->var_count >= JS_MAX_VARS) return;
    js_var_t* v = &vm->vars[vm->var_count++];
    strncpy(v->name, name, JS_NAME_LEN - 1);
    v->name[JS_NAME_LEN - 1] = '\0';
    v->val = val;
    v->scope = vm->scope;
    v->used = 1;
}

/* ==================== Promise & Microtask Kuyrugu ==================== */

static int32_t js_promise_new(js_vm_t* vm)
{
    if (vm->prom_count >= JS_MAX_PROMISES) return -1;
    int32_t id = vm->prom_count++;
    js_promise_t* p = &vm->proms[id];
    memset(p, 0, sizeof(*p));
    p->then_fn = -1;
    p->catch_fn = -1;
    p->next_prom = -1;
    p->used = 1;
    return id;
}

static void js_microtask_push(js_vm_t* vm, int32_t fn_idx, js_val_t arg, int32_t next_prom)
{
    if (fn_idx < 0 || fn_idx >= vm->func_count) return;
    if (vm->mt_tail - vm->mt_head >= JS_MAX_MICROTASKS) return;
    js_microtask_t* m = &vm->mtasks[vm->mt_tail % JS_MAX_MICROTASKS];
    m->fn_idx = fn_idx;
    m->arg = arg;
    m->next_prom = next_prom;
    vm->mt_tail++;
}

static void js_promise_settle(js_vm_t* vm, int32_t pid, uint8_t state, js_val_t val)
{
    if (pid < 0 || pid >= vm->prom_count) return;
    js_promise_t* p = &vm->proms[pid];
    if (p->state != 0) return;
    p->state = state;
    p->result = val;
    if (state == 1 && p->then_fn >= 0)
        js_microtask_push(vm, p->then_fn, val, p->next_prom);
    else if (state == 2 && p->catch_fn >= 0)
        js_microtask_push(vm, p->catch_fn, val, p->next_prom);
}

/* ==================== Lexer ==================== */

static void js_next_tok(js_vm_t* vm)
{
    const char* p = vm->pos;
    while (p < vm->end)
    {
        char c = *p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { p++; continue; }
        if (c == '/' && p + 1 < vm->end && p[1] == '/')
        {
            p += 2;
            while (p < vm->end && *p != '\n') p++;
            continue;
        }
        if (c == '/' && p + 1 < vm->end && p[1] == '*')
        {
            p += 2;
            while (p + 1 < vm->end && !(p[0] == '*' && p[1] == '/')) p++;
            p = (p + 1 < vm->end) ? (p + 2) : vm->end;
            continue;
        }
        break;
    }

    vm->pos = p;
    vm->cur.start = p;
    vm->cur.len = 0;
    vm->cur.num = 0;

    if (p >= vm->end) { vm->cur.type = TK_EOF; return; }

    char c = *p;
    if (js_is_alpha(c))
    {
        const char* st = p++;
        while (p < vm->end && js_is_alnum(*p)) p++;
        vm->cur.type = TK_IDENT;
        vm->cur.start = st;
        vm->cur.len = (uint32_t)(p - st);
        vm->pos = p;
        return;
    }
    if (js_is_digit(c))
    {
        int64_t val = 0;
        const char* st = p;
        while (p < vm->end && js_is_digit(*p))
        {
            val = val * 10 + (*p - '0');
            p++;
        }
        if (p < vm->end && *p == '.') { p++; while (p < vm->end && js_is_digit(*p)) p++; }
        vm->cur.type = TK_NUM;
        vm->cur.start = st;
        vm->cur.len = (uint32_t)(p - st);
        vm->cur.num = val;
        vm->pos = p;
        return;
    }
    if (c == '"' || c == '\'' || c == '`')
    {
        char q = c;
        p++;
        const char* st = p;
        while (p < vm->end && *p != q)
        {
            if (*p == '\\' && p + 1 < vm->end) p += 2;
            else p++;
        }
        vm->cur.type = TK_STR;
        vm->cur.start = st;
        vm->cur.len = (uint32_t)(p - st);
        if (p < vm->end && *p == q) p++;
        vm->pos = p;
        return;
    }

    p++;
    vm->cur.len = 1;
    switch (c)
    {
        case ';': vm->cur.type = TK_SEMI; break;
        case ',': vm->cur.type = TK_COMMA; break;
        case '.': vm->cur.type = TK_DOT; break;
        case ':': vm->cur.type = TK_COLON; break;
        case '?': vm->cur.type = TK_QMARK; break;
        case '(': vm->cur.type = TK_LPAREN; break;
        case ')': vm->cur.type = TK_RPAREN; break;
        case '{': vm->cur.type = TK_LBRACE; break;
        case '}': vm->cur.type = TK_RBRACE; break;
        case '[': vm->cur.type = TK_LBRACK; break;
        case ']': vm->cur.type = TK_RBRACK; break;
        case '*': vm->cur.type = TK_STAR; break;
        case '/': vm->cur.type = TK_SLASH; break;
        case '%': vm->cur.type = TK_PERCENT; break;
        case '+':
            if (p < vm->end && *p == '=') { p++; vm->cur.type = TK_PLUSEQ; }
            else vm->cur.type = TK_PLUS;
            break;
        case '-':
            if (p < vm->end && *p == '=') { p++; vm->cur.type = TK_MINUSEQ; }
            else vm->cur.type = TK_MINUS;
            break;
        case '=':
            if (p < vm->end && *p == '=')
            {
                p++;
                if (p < vm->end && *p == '=') { p++; vm->cur.type = TK_EQEQEQ; }
                else vm->cur.type = TK_EQEQ;
            }
            else if (p < vm->end && *p == '>') { p++; vm->cur.type = TK_ARROW; }
            else vm->cur.type = TK_EQ;
            break;
        case '!':
            if (p < vm->end && *p == '=')
            {
                p++;
                if (p < vm->end && *p == '=') { p++; vm->cur.type = TK_NEQEQ; }
                else vm->cur.type = TK_NEQ;
            }
            else vm->cur.type = TK_BANG;
            break;
        case '<':
            if (p < vm->end && *p == '=') { p++; vm->cur.type = TK_LE; }
            else vm->cur.type = TK_LT;
            break;
        case '>':
            if (p < vm->end && *p == '=') { p++; vm->cur.type = TK_GE; }
            else vm->cur.type = TK_GT;
            break;
        case '&':
            if (p < vm->end && *p == '&') { p++; vm->cur.type = TK_AND; }
            else vm->cur.type = TK_AND;
            break;
        case '|':
            if (p < vm->end && *p == '|') { p++; vm->cur.type = TK_OR; }
            else vm->cur.type = TK_OR;
            break;
        default:
            vm->cur.type = TK_SEMI;
            break;
    }
    vm->pos = p;
}

static int js_tok_is(const js_vm_t* vm, const char* kw)
{
    uint32_t klen = (uint32_t)strlen(kw);
    return vm->cur.type == TK_IDENT && vm->cur.len == klen &&
           memcmp(vm->cur.start, kw, klen) == 0;
}

static void js_tok_copy(const js_tok_t* t, char* out, size_t out_sz)
{
    size_t n = t->len;
    if (n + 1 > out_sz) n = out_sz - 1;
    if (n > 0) memcpy(out, t->start, n);
    out[n] = '\0';
}

/* ==================== Freestanding JSON.parse ==================== */

static const char* js_json_skip_ws(const char* p, const char* end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static js_val_t js_json_parse_val(js_vm_t* vm, const char** pp, const char* end, int depth)
{
    if (depth > 20) return js_undef();
    const char* p = js_json_skip_ws(*pp, end);
    if (p >= end) { *pp = p; return js_undef(); }

    if (*p == '"')
    {
        p++;
        const char* st = p;
        char buf[256];
        size_t bi = 0;
        while (p < end && *p != '"')
        {
            if (*p == '\\' && p + 1 < end)
            {
                p++;
                char ch = *p++;
                if (ch == 'n') ch = '\n';
                else if (ch == 't') ch = '\t';
                else if (ch == 'r') ch = '\r';
                if (bi + 1 < sizeof(buf)) buf[bi++] = ch;
            }
            else
            {
                if (bi + 1 < sizeof(buf)) buf[bi++] = *p;
                p++;
            }
        }
        (void)st;
        if (p < end && *p == '"') p++;
        *pp = p;
        return js_str_copy(vm, buf, (uint32_t)bi);
    }
    if (*p == '{')
    {
        p++;
        int32_t oid = js_obj_new(vm);
        js_val_t ov = js_undef();
        ov.type = JS_OBJ; ov.num = oid;
        for (;;)
        {
            p = js_json_skip_ws(p, end);
            if (p >= end || *p == '}') { if (p < end) p++; break; }
            js_val_t kv = js_json_parse_val(vm, &p, end, depth + 1);
            char key[JS_NAME_LEN];
            const char* ks = (kv.type == JS_STR) ? (vm->str_pool + kv.str_off) : "";
            strncpy(key, ks, JS_NAME_LEN - 1); key[JS_NAME_LEN - 1] = '\0';
            p = js_json_skip_ws(p, end);
            if (p < end && *p == ':') p++;
            js_val_t vv = js_json_parse_val(vm, &p, end, depth + 1);
            if (oid >= 0) js_obj_set(vm, oid, key, vv);
            p = js_json_skip_ws(p, end);
            if (p < end && *p == ',') p++;
            else { if (p < end && *p == '}') p++; break; }
        }
        *pp = p;
        return ov;
    }
    if (*p == '[')
    {
        p++;
        int32_t aid = js_arr_new(vm);
        js_val_t av = js_undef();
        av.type = JS_ARR; av.num = aid;
        for (;;)
        {
            p = js_json_skip_ws(p, end);
            if (p >= end || *p == ']') { if (p < end) p++; break; }
            js_val_t ev = js_json_parse_val(vm, &p, end, depth + 1);
            if (aid >= 0) js_arr_push(vm, aid, ev);
            p = js_json_skip_ws(p, end);
            if (p < end && *p == ',') p++;
            else { if (p < end && *p == ']') p++; break; }
        }
        *pp = p;
        return av;
    }
    if (*p == '-' || js_is_digit(*p))
    {
        int neg = 0;
        if (*p == '-') { neg = 1; p++; }
        int64_t n = 0;
        while (p < end && js_is_digit(*p)) { n = n * 10 + (*p - '0'); p++; }
        if (p < end && *p == '.') { p++; while (p < end && js_is_digit(*p)) p++; }
        *pp = p;
        return js_num(neg ? -n : n);
    }
    if (p + 4 <= end && memcmp(p, "true", 4) == 0)  { *pp = p + 4; return js_bool(1); }
    if (p + 5 <= end && memcmp(p, "false", 5) == 0) { *pp = p + 5; return js_bool(0); }
    if (p + 4 <= end && memcmp(p, "null", 4) == 0)  { *pp = p + 4; return js_null(); }
    *pp = p + 1;
    return js_undef();
}

/* ==================== DOM Style Yardimcisi ==================== */

static void js_node_append_style(be_engine_t* eng, int32_t idx, const char* prop, const char* val)
{
    if (idx < 0 || idx >= eng->dom_count) return;
    char* dst = eng->dom[idx].style_attr;
    size_t cur = strlen(dst);
    if (cur + strlen(prop) + strlen(val) + 4 >= sizeof(eng->dom[idx].style_attr)) return;
    snprintf(dst + cur, sizeof(eng->dom[idx].style_attr) - cur, "%s:%s;", prop, val);
}

static js_val_t js_node_get_prop(js_vm_t* vm, int32_t idx, const char* prop)
{
    if (idx < 0 || idx >= vm->eng->dom_count) return js_undef();
    be_node_t* n = &vm->eng->dom[idx];
    if (strcmp(prop, "appendChild") == 0)  return js_native(JS_NAT_EL_APPEND_CHILD);
    if (strcmp(prop, "setAttribute") == 0) return js_native(JS_NAT_EL_SET_ATTR);
    if (strcmp(prop, "getAttribute") == 0) return js_native(JS_NAT_EL_GET_ATTR);
    if (strcmp(prop, "attachShadow") == 0) return js_native(JS_NAT_EL_ATTACH_SHADOW);
    if (strcmp(prop, "id") == 0)           return js_str_cstr(vm, n->id);
    if (strcmp(prop, "className") == 0)    return js_str_cstr(vm, n->cls);
    if (strcmp(prop, "tagName") == 0)      return js_str_cstr(vm, n->tag);
    if (strcmp(prop, "href") == 0)         return js_str_cstr(vm, n->href);
    if (strcmp(prop, "shadowRoot") == 0)
        return (n->shadow_root >= 0) ? js_node_val(n->shadow_root) : js_null();
    if (strcmp(prop, "textContent") == 0 && n->type == BE_NODE_TEXT)
        return js_str_copy(vm, vm->eng->text_pool + n->text_off, n->text_len);
    if (strcmp(prop, "style") == 0)
    {
        int32_t oid = js_obj_new(vm);
        js_val_t ov = js_undef();
        ov.type = JS_OBJ; ov.num = oid;
        if (oid >= 0) js_obj_set(vm, oid, "__node", js_node_val(idx));
        return ov;
    }
    return js_undef();
}

static void js_node_set_prop(js_vm_t* vm, int32_t idx, const char* prop, js_val_t val)
{
    if (idx < 0 || idx >= vm->eng->dom_count) return;
    be_node_t* n = &vm->eng->dom[idx];
    char tmp[64];
    const char* s = js_val_cstr(vm, val, tmp, sizeof(tmp));
    if (strcmp(prop, "id") == 0)
    {
        strncpy(n->id, s, sizeof(n->id) - 1); n->id[sizeof(n->id) - 1] = '\0';
    }
    else if (strcmp(prop, "className") == 0)
    {
        strncpy(n->cls, s, sizeof(n->cls) - 1); n->cls[sizeof(n->cls) - 1] = '\0';
    }
    else if (strcmp(prop, "href") == 0)
    {
        strncpy(n->href, s, sizeof(n->href) - 1); n->href[sizeof(n->href) - 1] = '\0';
    }
    else if (strcmp(prop, "textContent") == 0 || strcmp(prop, "innerText") == 0 || strcmp(prop, "innerHTML") == 0)
    {
        be_dom_set_text(vm->eng, idx, s);
    }
}

/* ==================== Native API Cagrilari ==================== */

static js_val_t js_call_func(js_vm_t* vm, int32_t fn_idx, js_val_t* args, int32_t argc);

static js_val_t js_call_native(js_vm_t* vm, js_native_id_t id, js_val_t self, js_val_t* args, int32_t argc)
{
    char t0[256], t1[256];
    switch (id)
    {
        case JS_NAT_DOC_CREATE_ELEMENT:
        {
            if (argc < 1) return js_null();
            const char* tag = js_val_cstr(vm, args[0], t0, sizeof(t0));
            int32_t idx = be_dom_create_element(vm->eng, tag);
            if (idx < 0) return js_null();
            /* Kayitli Custom Element varsa constructor'i calistir */
            for (int32_t i = 0; i < vm->cust_count; i++)
            {
                if (js_eq_ci(vm->cust[i].tag, tag))
                {
                    js_val_t self_el = js_node_val(idx);
                    js_call_func(vm, vm->cust[i].ctor_fn, &self_el, 1);
                    break;
                }
            }
            return js_node_val(idx);
        }
        case JS_NAT_DOC_CREATE_TEXT:
        {
            const char* txt = (argc >= 1) ? js_val_cstr(vm, args[0], t0, sizeof(t0)) : "";
            int32_t idx = be_dom_create_text(vm->eng, txt);
            return (idx >= 0) ? js_node_val(idx) : js_null();
        }
        case JS_NAT_DOC_GET_BY_ID:
        {
            if (argc < 1) return js_null();
            int32_t idx = be_dom_find_by_id(vm->eng, js_val_cstr(vm, args[0], t0, sizeof(t0)));
            return (idx >= 0) ? js_node_val(idx) : js_null();
        }
        case JS_NAT_DOC_QUERY_SEL:
        {
            if (argc < 1) return js_null();
            int32_t idx = be_dom_find_by_selector(vm->eng, js_val_cstr(vm, args[0], t0, sizeof(t0)));
            return (idx >= 0) ? js_node_val(idx) : js_null();
        }
        case JS_NAT_EL_APPEND_CHILD:
        {
            if (self.type == JS_NODE && argc >= 1 && args[0].type == JS_NODE)
            {
                be_dom_append_child(vm->eng, (int32_t)self.num, (int32_t)args[0].num);
                return args[0];
            }
            return js_null();
        }
        case JS_NAT_EL_SET_ATTR:
        {
            if (self.type == JS_NODE && argc >= 2)
            {
                int32_t idx = (int32_t)self.num;
                const char* k = js_val_cstr(vm, args[0], t0, sizeof(t0));
                const char* v = js_val_cstr(vm, args[1], t1, sizeof(t1));
                be_node_t* n = &vm->eng->dom[idx];
                if (js_eq_ci(k, "id"))         { strncpy(n->id, v, sizeof(n->id) - 1); n->id[sizeof(n->id) - 1] = '\0'; }
                else if (js_eq_ci(k, "class")) { strncpy(n->cls, v, sizeof(n->cls) - 1); n->cls[sizeof(n->cls) - 1] = '\0'; }
                else if (js_eq_ci(k, "href"))  { strncpy(n->href, v, sizeof(n->href) - 1); n->href[sizeof(n->href) - 1] = '\0'; }
                else if (js_eq_ci(k, "style")) { strncpy(n->style_attr, v, sizeof(n->style_attr) - 1); n->style_attr[sizeof(n->style_attr) - 1] = '\0'; }
                else if (js_eq_ci(k, "alt"))   { strncpy(n->alt, v, sizeof(n->alt) - 1); n->alt[sizeof(n->alt) - 1] = '\0'; }
                else if (js_eq_ci(k, "value")) { strncpy(n->val, v, sizeof(n->val) - 1); n->val[sizeof(n->val) - 1] = '\0'; }
                else if (js_eq_ci(k, "type"))  { strncpy(n->input_type, v, sizeof(n->input_type) - 1); n->input_type[sizeof(n->input_type) - 1] = '\0'; }
            }
            return js_undef();
        }
        case JS_NAT_EL_GET_ATTR:
        {
            if (self.type == JS_NODE && argc >= 1)
            {
                be_node_t* n = &vm->eng->dom[(int32_t)self.num];
                const char* k = js_val_cstr(vm, args[0], t0, sizeof(t0));
                if (js_eq_ci(k, "id"))    return js_str_cstr(vm, n->id);
                if (js_eq_ci(k, "class")) return js_str_cstr(vm, n->cls);
                if (js_eq_ci(k, "href"))  return js_str_cstr(vm, n->href);
                if (js_eq_ci(k, "style")) return js_str_cstr(vm, n->style_attr);
            }
            return js_null();
        }
        case JS_NAT_EL_ATTACH_SHADOW:
        {
            if (self.type == JS_NODE)
            {
                int32_t sr = be_dom_attach_shadow(vm->eng, (int32_t)self.num);
                return (sr >= 0) ? js_node_val(sr) : js_null();
            }
            return js_null();
        }
        case JS_NAT_CUST_DEFINE:
        {
            if (argc >= 2 && args[1].type == JS_FUNC && vm->cust_count < JS_MAX_CUST_EL)
            {
                const char* tag = js_val_cstr(vm, args[0], t0, sizeof(t0));
                strncpy(vm->cust[vm->cust_count].tag, tag, JS_NAME_LEN - 1);
                vm->cust[vm->cust_count].tag[JS_NAME_LEN - 1] = '\0';
                vm->cust[vm->cust_count].ctor_fn = (int32_t)args[1].num;
                vm->cust_count++;
                vm->eng->custom_elements_count = vm->cust_count;
            }
            return js_undef();
        }
        case JS_NAT_CUST_GET:
        {
            if (argc >= 1)
            {
                const char* tag = js_val_cstr(vm, args[0], t0, sizeof(t0));
                for (int32_t i = 0; i < vm->cust_count; i++)
                {
                    if (js_eq_ci(vm->cust[i].tag, tag))
                    {
                        js_val_t fv = js_undef();
                        fv.type = JS_FUNC; fv.num = vm->cust[i].ctor_fn;
                        return fv;
                    }
                }
            }
            return js_undef();
        }
        case JS_NAT_PROM_RESOLVE:
        {
            int32_t pid = js_promise_new(vm);
            if (pid >= 0) js_promise_settle(vm, pid, 1, (argc >= 1) ? args[0] : js_undef());
            js_val_t pv = js_undef(); pv.type = JS_PROMISE; pv.num = pid;
            return pv;
        }
        case JS_NAT_PROM_REJECT:
        {
            int32_t pid = js_promise_new(vm);
            if (pid >= 0) js_promise_settle(vm, pid, 2, (argc >= 1) ? args[0] : js_undef());
            js_val_t pv = js_undef(); pv.type = JS_PROMISE; pv.num = pid;
            return pv;
        }
        case JS_NAT_PROM_THEN:
        {
            if (self.type != JS_PROMISE || argc < 1 || args[0].type != JS_FUNC) return self;
            int32_t pid = (int32_t)self.num;
            int32_t np = js_promise_new(vm);
            vm->proms[pid].then_fn = (int32_t)args[0].num;
            vm->proms[pid].next_prom = np;
            if (vm->proms[pid].state == 1)
                js_microtask_push(vm, (int32_t)args[0].num, vm->proms[pid].result, np);
            js_val_t pv = js_undef(); pv.type = JS_PROMISE; pv.num = np;
            return pv;
        }
        case JS_NAT_PROM_CATCH:
        {
            if (self.type != JS_PROMISE || argc < 1 || args[0].type != JS_FUNC) return self;
            int32_t pid = (int32_t)self.num;
            int32_t np = js_promise_new(vm);
            vm->proms[pid].catch_fn = (int32_t)args[0].num;
            vm->proms[pid].next_prom = np;
            if (vm->proms[pid].state == 2)
                js_microtask_push(vm, (int32_t)args[0].num, vm->proms[pid].result, np);
            js_val_t pv = js_undef(); pv.type = JS_PROMISE; pv.num = np;
            return pv;
        }
        case JS_NAT_FETCH:
        {
            int32_t pid = js_promise_new(vm);
            js_val_t pv = js_undef(); pv.type = JS_PROMISE; pv.num = pid;
            if (pid < 0 || argc < 1) return pv;
            const char* url = js_val_cstr(vm, args[0], t0, sizeof(t0));
            if (vm->eng->fetch_cb)
            {
                char* buf = (char*)kmalloc(JS_FETCH_BUF);
                if (buf)
                {
                    buf[0] = '\0';
                    int status = 0;
                    int rc = vm->eng->fetch_cb(vm->eng->fetch_user, url, buf, JS_FETCH_BUF, &status);
                    if (rc == 0)
                    {
                        int32_t ro = js_obj_new(vm);
                        js_val_t rv = js_undef(); rv.type = JS_OBJ; rv.num = ro;
                        js_obj_set(vm, ro, "ok", js_bool(status >= 200 && status < 300));
                        js_obj_set(vm, ro, "status", js_num(status));
                        js_obj_set(vm, ro, "__body", js_str_cstr(vm, buf));
                        js_obj_set(vm, ro, "text", js_native(JS_NAT_RESP_TEXT));
                        js_obj_set(vm, ro, "json", js_native(JS_NAT_RESP_JSON));
                        js_promise_settle(vm, pid, 1, rv);
                    }
                    else
                    {
                        js_promise_settle(vm, pid, 2, js_str_cstr(vm, "fetch error"));
                    }
                    kfree(buf);
                }
            }
            else
            {
                js_promise_settle(vm, pid, 2, js_str_cstr(vm, "no fetch backend"));
            }
            return pv;
        }
        case JS_NAT_RESP_TEXT:
        {
            if (self.type == JS_OBJ)
            {
                js_val_t body = js_obj_get(vm, (int32_t)self.num, "__body");
                int32_t pid = js_promise_new(vm);
                if (pid >= 0) js_promise_settle(vm, pid, 1, body);
                js_val_t pv = js_undef(); pv.type = JS_PROMISE; pv.num = pid;
                return pv;
            }
            return js_undef();
        }
        case JS_NAT_RESP_JSON:
        {
            if (self.type == JS_OBJ)
            {
                js_val_t body = js_obj_get(vm, (int32_t)self.num, "__body");
                js_val_t parsed = js_undef();
                if (body.type == JS_STR)
                {
                    const char* p = vm->str_pool + body.str_off;
                    parsed = js_json_parse_val(vm, &p, p + body.str_len, 0);
                }
                int32_t pid = js_promise_new(vm);
                if (pid >= 0) js_promise_settle(vm, pid, 1, parsed);
                js_val_t pv = js_undef(); pv.type = JS_PROMISE; pv.num = pid;
                return pv;
            }
            return js_undef();
        }
        case JS_NAT_JSON_PARSE:
        {
            if (argc < 1 || args[0].type != JS_STR) return js_undef();
            const char* p = vm->str_pool + args[0].str_off;
            return js_json_parse_val(vm, &p, p + args[0].str_len, 0);
        }
        case JS_NAT_ARR_PUSH:
        {
            if (self.type == JS_ARR && argc >= 1)
            {
                js_arr_push(vm, (int32_t)self.num, args[0]);
                return js_num(vm->arrs[(int32_t)self.num].len);
            }
            return js_num(0);
        }
        case JS_NAT_CONSOLE_LOG:
        {
            return js_undef();
        }
        default:
            return js_undef();
    }
}

/* ==================== Recursive-Descent Parser / Evaluator ==================== */

static js_val_t js_parse_expr(js_vm_t* vm);
static void     js_parse_stmt(js_vm_t* vm);
static void     js_drain_microtasks(js_vm_t* vm);

static js_val_t js_eval_primary(js_vm_t* vm)
{
    if (++vm->steps > JS_MAX_STEPS || vm->depth > JS_MAX_DEPTH) return js_undef();

    if (js_tok_is(vm, "await"))
    {
        js_next_tok(vm);
        js_val_t av = js_eval_primary(vm);
        js_drain_microtasks(vm);
        if (av.type == JS_PROMISE && av.num >= 0 && av.num < vm->prom_count)
            return vm->proms[av.num].result;
        return av;
    }

    if (vm->cur.type == TK_NUM)
    {
        js_val_t v = js_num(vm->cur.num);
        js_next_tok(vm);
        return v;
    }
    if (vm->cur.type == TK_STR)
    {
        js_val_t v = js_str_copy(vm, vm->cur.start, vm->cur.len);
        js_next_tok(vm);
        return v;
    }
    if (js_tok_is(vm, "true"))      { js_next_tok(vm); return js_bool(1); }
    if (js_tok_is(vm, "false"))     { js_next_tok(vm); return js_bool(0); }
    if (js_tok_is(vm, "null"))      { js_next_tok(vm); return js_null(); }
    if (js_tok_is(vm, "undefined")) { js_next_tok(vm); return js_undef(); }
    if (js_tok_is(vm, "this"))      { js_next_tok(vm); return vm->cur_this; }

    /* function (...) { ... } expression */
    if (js_tok_is(vm, "function"))
    {
        js_next_tok(vm);
        char fname[JS_NAME_LEN]; fname[0] = '\0';
        if (vm->cur.type == TK_IDENT) { js_tok_copy(&vm->cur, fname, sizeof(fname)); js_next_tok(vm); }
        int32_t fi = (vm->func_count < JS_MAX_FUNCS) ? vm->func_count++ : -1;
        if (fi >= 0) { memset(&vm->funcs[fi], 0, sizeof(js_func_t)); vm->funcs[fi].used = 1; strncpy(vm->funcs[fi].name, fname, JS_NAME_LEN - 1); }
        if (vm->cur.type == TK_LPAREN)
        {
            js_next_tok(vm);
            while (vm->cur.type != TK_RPAREN && vm->cur.type != TK_EOF)
            {
                if (vm->cur.type == TK_IDENT && fi >= 0 && vm->funcs[fi].param_count < 4)
                    js_tok_copy(&vm->cur, vm->funcs[fi].params[vm->funcs[fi].param_count++], JS_NAME_LEN);
                js_next_tok(vm);
                if (vm->cur.type == TK_COMMA) js_next_tok(vm);
            }
            if (vm->cur.type == TK_RPAREN) js_next_tok(vm);
        }
        if (vm->cur.type == TK_LBRACE)
        {
            const char* bst = vm->pos;
            int br = 1;
            while (vm->pos < vm->end && br > 0)
            {
                if (*vm->pos == '{') br++;
                else if (*vm->pos == '}') br--;
                vm->pos++;
            }
            if (fi >= 0)
            {
                vm->funcs[fi].body_start = bst;
                vm->funcs[fi].body_len = (uint32_t)((vm->pos - bst) > 0 ? (vm->pos - bst - 1) : 0);
            }
            js_next_tok(vm);
        }
        js_val_t fv = js_undef();
        if (fi >= 0) { fv.type = JS_FUNC; fv.num = fi; }
        return fv;
    }

    /* Array literal [...] */
    if (vm->cur.type == TK_LBRACK)
    {
        js_next_tok(vm);
        int32_t aid = js_arr_new(vm);
        js_val_t av = js_undef(); av.type = JS_ARR; av.num = aid;
        while (vm->cur.type != TK_RBRACK && vm->cur.type != TK_EOF)
        {
            js_val_t ev = js_parse_expr(vm);
            if (aid >= 0) js_arr_push(vm, aid, ev);
            if (vm->cur.type == TK_COMMA) js_next_tok(vm);
            else break;
        }
        if (vm->cur.type == TK_RBRACK) js_next_tok(vm);
        return av;
    }

    /* Object literal { k: v, ... } */
    if (vm->cur.type == TK_LBRACE)
    {
        js_next_tok(vm);
        int32_t oid = js_obj_new(vm);
        js_val_t ov = js_undef(); ov.type = JS_OBJ; ov.num = oid;
        while (vm->cur.type != TK_RBRACE && vm->cur.type != TK_EOF)
        {
            char key[JS_NAME_LEN]; key[0] = '\0';
            if (vm->cur.type == TK_IDENT || vm->cur.type == TK_STR)
            {
                js_tok_copy(&vm->cur, key, sizeof(key));
                js_next_tok(vm);
            }
            else { js_next_tok(vm); continue; }
            if (vm->cur.type == TK_COLON)
            {
                js_next_tok(vm);
                js_val_t vv = js_parse_expr(vm);
                if (oid >= 0) js_obj_set(vm, oid, key, vv);
            }
            if (vm->cur.type == TK_COMMA) js_next_tok(vm);
            else break;
        }
        if (vm->cur.type == TK_RBRACE) js_next_tok(vm);
        return ov;
    }

    /* Parenthesized expr veya arrow function */
    if (vm->cur.type == TK_LPAREN)
    {
        const char* saved_pos = vm->pos;
        js_tok_t saved_cur = vm->cur;
        js_next_tok(vm);
        /* Arrow kontrolu: () => ... veya (a,b) => ... */
        int is_arrow = 0;
        char params[4][JS_NAME_LEN];
        int32_t pc = 0;
        if (vm->cur.type == TK_RPAREN)
        {
            js_next_tok(vm);
            if (vm->cur.type == TK_ARROW) is_arrow = 1;
        }
        else if (vm->cur.type == TK_IDENT)
        {
            while (vm->cur.type == TK_IDENT && pc < 4)
            {
                js_tok_copy(&vm->cur, params[pc++], JS_NAME_LEN);
                js_next_tok(vm);
                if (vm->cur.type == TK_COMMA) js_next_tok(vm);
                else break;
            }
            if (vm->cur.type == TK_RPAREN)
            {
                js_next_tok(vm);
                if (vm->cur.type == TK_ARROW) is_arrow = 1;
            }
        }
        if (is_arrow)
        {
            int32_t fi = (vm->func_count < JS_MAX_FUNCS) ? vm->func_count++ : -1;
            if (fi >= 0)
            {
                memset(&vm->funcs[fi], 0, sizeof(js_func_t));
                vm->funcs[fi].used = 1;
                vm->funcs[fi].is_arrow = 1;
                vm->funcs[fi].param_count = pc;
                for (int32_t i = 0; i < pc; i++) strncpy(vm->funcs[fi].params[i], params[i], JS_NAME_LEN - 1);
            }
            js_next_tok(vm); /* => gec */
            if (vm->cur.type == TK_LBRACE)
            {
                const char* bst = vm->pos;
                int br = 1;
                while (vm->pos < vm->end && br > 0)
                {
                    if (*vm->pos == '{') br++;
                    else if (*vm->pos == '}') br--;
                    vm->pos++;
                }
                if (fi >= 0)
                {
                    vm->funcs[fi].body_start = bst;
                    vm->funcs[fi].body_len = (uint32_t)((vm->pos - bst) > 0 ? (vm->pos - bst - 1) : 0);
                }
                js_next_tok(vm);
            }
            else
            {
                const char* bst = vm->cur.start;
                while (vm->cur.type != TK_COMMA && vm->cur.type != TK_RPAREN &&
                       vm->cur.type != TK_SEMI && vm->cur.type != TK_RBRACE &&
                       vm->cur.type != TK_EOF)
                    js_next_tok(vm);
                if (fi >= 0)
                {
                    vm->funcs[fi].body_start = bst;
                    vm->funcs[fi].body_len = (uint32_t)(vm->cur.start - bst);
                }
            }
            js_val_t fv = js_undef();
            if (fi >= 0) { fv.type = JS_FUNC; fv.num = fi; }
            return fv;
        }
        /* Normal parantezli ifade */
        vm->pos = saved_pos;
        vm->cur = saved_cur;
        js_next_tok(vm);
        js_val_t inner = js_parse_expr(vm);
        if (vm->cur.type == TK_RPAREN) js_next_tok(vm);
        return inner;
    }

    if (js_tok_is(vm, "new"))
    {
        js_next_tok(vm);
        return js_eval_primary(vm);
    }

    if (vm->cur.type == TK_IDENT)
    {
        char name[JS_NAME_LEN];
        js_tok_copy(&vm->cur, name, sizeof(name));
        js_next_tok(vm);
        if (vm->cur.type == TK_ARROW)
        {
            int32_t fi = (vm->func_count < JS_MAX_FUNCS) ? vm->func_count++ : -1;
            if (fi >= 0)
            {
                memset(&vm->funcs[fi], 0, sizeof(js_func_t));
                vm->funcs[fi].used = 1;
                vm->funcs[fi].is_arrow = 1;
                vm->funcs[fi].param_count = 1;
                strncpy(vm->funcs[fi].params[0], name, JS_NAME_LEN - 1);
            }
            js_next_tok(vm);
            if (vm->cur.type == TK_LBRACE)
            {
                const char* bst = vm->pos;
                int br = 1;
                while (vm->pos < vm->end && br > 0)
                {
                    if (*vm->pos == '{') br++;
                    else if (*vm->pos == '}') br--;
                    vm->pos++;
                }
                if (fi >= 0)
                {
                    vm->funcs[fi].body_start = bst;
                    vm->funcs[fi].body_len = (uint32_t)((vm->pos - bst) > 0 ? (vm->pos - bst - 1) : 0);
                }
                js_next_tok(vm);
            }
            else
            {
                const char* bst = vm->cur.start;
                while (vm->cur.type != TK_COMMA && vm->cur.type != TK_RPAREN &&
                       vm->cur.type != TK_SEMI && vm->cur.type != TK_RBRACE &&
                       vm->cur.type != TK_EOF)
                    js_next_tok(vm);
                if (fi >= 0)
                {
                    vm->funcs[fi].body_start = bst;
                    vm->funcs[fi].body_len = (uint32_t)(vm->cur.start - bst);
                }
            }
            js_val_t fv = js_undef();
            if (fi >= 0) { fv.type = JS_FUNC; fv.num = fi; }
            return fv;
        }
        return js_var_get(vm, name);
    }

    js_next_tok(vm);
    return js_undef();
}

static js_val_t js_get_member(js_vm_t* vm, js_val_t obj, const char* prop)
{
    if (obj.type == JS_OBJ)
    {
        if ((int32_t)obj.num == vm->obj_document)
        {
            if (strcmp(prop, "body") == 0)
            {
                int32_t bi = be_dom_find_by_selector(vm->eng, "body");
                return (bi >= 0) ? js_node_val(bi) : js_node_val(0);
            }
            if (strcmp(prop, "head") == 0)
            {
                int32_t hi = be_dom_find_by_selector(vm->eng, "head");
                return (hi >= 0) ? js_node_val(hi) : js_null();
            }
            if (strcmp(prop, "title") == 0)
                return js_str_cstr(vm, vm->eng->title);
        }
        return js_obj_get(vm, (int32_t)obj.num, prop);
    }
    if (obj.type == JS_NODE) return js_node_get_prop(vm, (int32_t)obj.num, prop);
    if (obj.type == JS_PROMISE)
    {
        if (strcmp(prop, "then") == 0)  return js_native(JS_NAT_PROM_THEN);
        if (strcmp(prop, "catch") == 0) return js_native(JS_NAT_PROM_CATCH);
    }
    if (obj.type == JS_ARR)
    {
        if (strcmp(prop, "length") == 0) return js_num(vm->arrs[(int32_t)obj.num].len);
        if (strcmp(prop, "push") == 0)   return js_native(JS_NAT_ARR_PUSH);
    }
    if (obj.type == JS_STR)
    {
        if (strcmp(prop, "length") == 0) return js_num(obj.str_len);
    }
    return js_undef();
}

static js_val_t js_eval_postfix(js_vm_t* vm)
{
    js_val_t val = js_eval_primary(vm);
    js_val_t self = vm->cur_this;
    for (;;)
    {
        if (++vm->steps > JS_MAX_STEPS) break;
        if (vm->cur.type == TK_DOT)
        {
            js_next_tok(vm);
            if (vm->cur.type == TK_IDENT)
            {
                char prop[JS_NAME_LEN];
                js_tok_copy(&vm->cur, prop, sizeof(prop));
                js_next_tok(vm);
                if (vm->cur.type == TK_EQ)
                {
                    js_next_tok(vm);
                    js_val_t rhs = js_parse_expr(vm);
                    if (val.type == JS_OBJ)
                    {
                        js_val_t node_ref = js_obj_get(vm, (int32_t)val.num, "__node");
                        if (node_ref.type == JS_NODE)
                        {
                            char tmp[64];
                            js_node_append_style(vm->eng, (int32_t)node_ref.num, prop, js_val_cstr(vm, rhs, tmp, sizeof(tmp)));
                        }
                        else if ((int32_t)val.num == vm->obj_document && strcmp(prop, "title") == 0)
                        {
                            char tmp[BE_TITLE_MAX];
                            strncpy(vm->eng->title, js_val_cstr(vm, rhs, tmp, sizeof(tmp)), BE_TITLE_MAX - 1);
                            vm->eng->title[BE_TITLE_MAX - 1] = '\0';
                        }
                        else
                        {
                            js_obj_set(vm, (int32_t)val.num, prop, rhs);
                        }
                    }
                    else if (val.type == JS_NODE)
                    {
                        js_node_set_prop(vm, (int32_t)val.num, prop, rhs);
                    }
                    return rhs;
                }
                self = val;
                val = js_get_member(vm, val, prop);
            }
        }
        else if (vm->cur.type == TK_LBRACK)
        {
            js_next_tok(vm);
            js_val_t idx = js_parse_expr(vm);
            if (vm->cur.type == TK_RBRACK) js_next_tok(vm);
            if (val.type == JS_ARR && idx.type == JS_NUM &&
                idx.num >= 0 && idx.num < vm->arrs[(int32_t)val.num].len)
            {
                self = val;
                val = vm->arrs[(int32_t)val.num].items[idx.num];
            }
            else if (val.type == JS_OBJ && idx.type == JS_STR)
            {
                self = val;
                val = js_obj_get(vm, (int32_t)val.num, vm->str_pool + idx.str_off);
            }
            else
            {
                val = js_undef();
            }
        }
        else if (vm->cur.type == TK_LPAREN)
        {
            js_next_tok(vm);
            js_val_t args[6];
            int32_t argc = 0;
            while (vm->cur.type != TK_RPAREN && vm->cur.type != TK_EOF)
            {
                js_val_t av = js_parse_expr(vm);
                if (argc < 6) args[argc++] = av;
                if (vm->cur.type == TK_COMMA) js_next_tok(vm);
                else break;
            }
            if (vm->cur.type == TK_RPAREN) js_next_tok(vm);
            if (val.type == JS_NATIVE)
                val = js_call_native(vm, (js_native_id_t)val.num, self, args, argc);
            else if (val.type == JS_FUNC)
            {
                js_val_t old_this = vm->cur_this;
                vm->cur_this = self;
                val = js_call_func(vm, (int32_t)val.num, args, argc);
                vm->cur_this = old_this;
            }
            else
                val = js_undef();
            self = vm->cur_this;
        }
        else
        {
            break;
        }
    }
    return val;
}

static js_val_t js_eval_unary(js_vm_t* vm)
{
    if (vm->cur.type == TK_BANG)  { js_next_tok(vm); return js_bool(!js_truthy(vm, js_eval_unary(vm))); }
    if (vm->cur.type == TK_MINUS) { js_next_tok(vm); js_val_t v = js_eval_unary(vm); return js_num(-v.num); }
    if (js_tok_is(vm, "typeof"))
    {
        js_next_tok(vm);
        js_val_t v = js_eval_unary(vm);
        if (v.type == JS_NUM) return js_str_cstr(vm, "number");
        if (v.type == JS_STR) return js_str_cstr(vm, "string");
        if (v.type == JS_BOOL) return js_str_cstr(vm, "boolean");
        if (v.type == JS_FUNC || v.type == JS_NATIVE) return js_str_cstr(vm, "function");
        if (v.type == JS_UNDEF) return js_str_cstr(vm, "undefined");
        return js_str_cstr(vm, "object");
    }
    return js_eval_postfix(vm);
}

static js_val_t js_eval_mul(js_vm_t* vm)
{
    js_val_t l = js_eval_unary(vm);
    while (vm->cur.type == TK_STAR || vm->cur.type == TK_SLASH || vm->cur.type == TK_PERCENT)
    {
        js_tok_type_t op = vm->cur.type;
        js_next_tok(vm);
        js_val_t r = js_eval_unary(vm);
        if (op == TK_STAR) l = js_num(l.num * r.num);
        else if (op == TK_SLASH) l = js_num(r.num != 0 ? (l.num / r.num) : 0);
        else l = js_num(r.num != 0 ? (l.num % r.num) : 0);
    }
    return l;
}

static js_val_t js_eval_add(js_vm_t* vm)
{
    js_val_t l = js_eval_mul(vm);
    while (vm->cur.type == TK_PLUS || vm->cur.type == TK_MINUS)
    {
        js_tok_type_t op = vm->cur.type;
        js_next_tok(vm);
        js_val_t r = js_eval_mul(vm);
        if (op == TK_PLUS && (l.type == JS_STR || r.type == JS_STR))
        {
            char t0[128], t1[128], out[256];
            snprintf(out, sizeof(out), "%s%s", js_val_cstr(vm, l, t0, sizeof(t0)), js_val_cstr(vm, r, t1, sizeof(t1)));
            l = js_str_cstr(vm, out);
        }
        else if (op == TK_PLUS) l = js_num(l.num + r.num);
        else l = js_num(l.num - r.num);
    }
    return l;
}

static js_val_t js_eval_cmp(js_vm_t* vm)
{
    js_val_t l = js_eval_add(vm);
    while (vm->cur.type == TK_LT || vm->cur.type == TK_LE ||
           vm->cur.type == TK_GT || vm->cur.type == TK_GE)
    {
        js_tok_type_t op = vm->cur.type;
        js_next_tok(vm);
        js_val_t r = js_eval_add(vm);
        if (op == TK_LT) l = js_bool(l.num < r.num);
        else if (op == TK_LE) l = js_bool(l.num <= r.num);
        else if (op == TK_GT) l = js_bool(l.num > r.num);
        else l = js_bool(l.num >= r.num);
    }
    return l;
}

static js_val_t js_eval_eq(js_vm_t* vm)
{
    js_val_t l = js_eval_cmp(vm);
    while (vm->cur.type == TK_EQEQ || vm->cur.type == TK_EQEQEQ ||
           vm->cur.type == TK_NEQ || vm->cur.type == TK_NEQEQ)
    {
        js_tok_type_t op = vm->cur.type;
        js_next_tok(vm);
        js_val_t r = js_eval_cmp(vm);
        int eq = js_equals(vm, l, r);
        l = js_bool((op == TK_EQEQ || op == TK_EQEQEQ) ? eq : !eq);
    }
    return l;
}

static js_val_t js_eval_logic(js_vm_t* vm)
{
    js_val_t l = js_eval_eq(vm);
    while (vm->cur.type == TK_AND || vm->cur.type == TK_OR)
    {
        js_tok_type_t op = vm->cur.type;
        js_next_tok(vm);
        js_val_t r = js_eval_eq(vm);
        l = (op == TK_AND) ? (js_truthy(vm, l) ? r : l) : (js_truthy(vm, l) ? l : r);
    }
    return l;
}

static js_val_t js_parse_expr(js_vm_t* vm)
{
    if (++vm->steps > JS_MAX_STEPS || vm->depth > JS_MAX_DEPTH) return js_undef();
    /* Basit degisken atamasi: ident = expr */
    if (vm->cur.type == TK_IDENT)
    {
        const char* sp = vm->pos;
        js_tok_t sc = vm->cur;
        char name[JS_NAME_LEN];
        js_tok_copy(&vm->cur, name, sizeof(name));
        js_next_tok(vm);
        if (vm->cur.type == TK_EQ)
        {
            js_next_tok(vm);
            js_val_t rhs = js_parse_expr(vm);
            js_var_set(vm, name, rhs, 0);
            return rhs;
        }
        if (vm->cur.type == TK_PLUSEQ)
        {
            js_next_tok(vm);
            js_val_t rhs = js_parse_expr(vm);
            js_val_t cur = js_var_get(vm, name);
            js_val_t res = js_num(cur.num + rhs.num);
            js_var_set(vm, name, res, 0);
            return res;
        }
        vm->pos = sp;
        vm->cur = sc;
    }

    js_val_t c = js_eval_logic(vm);
    if (vm->cur.type == TK_QMARK)
    {
        js_next_tok(vm);
        js_val_t t = js_parse_expr(vm);
        if (vm->cur.type == TK_COLON) js_next_tok(vm);
        js_val_t f = js_parse_expr(vm);
        return js_truthy(vm, c) ? t : f;
    }
    return c;
}

static void js_parse_block(js_vm_t* vm)
{
    if (vm->cur.type != TK_LBRACE) { js_parse_stmt(vm); return; }
    js_next_tok(vm);
    vm->scope++;
    int32_t saved_vc = vm->var_count;
    while (vm->cur.type != TK_RBRACE && vm->cur.type != TK_EOF &&
           !vm->returning && vm->steps <= JS_MAX_STEPS)
    {
        js_parse_stmt(vm);
    }
    vm->var_count = saved_vc;
    vm->scope--;
    if (vm->cur.type == TK_RBRACE) js_next_tok(vm);
}

static void js_skip_stmt(js_vm_t* vm)
{
    if (vm->cur.type == TK_LBRACE)
    {
        int br = 1;
        while (vm->pos < vm->end && br > 0)
        {
            if (*vm->pos == '{') br++;
            else if (*vm->pos == '}') br--;
            vm->pos++;
        }
        js_next_tok(vm);
        return;
    }
    while (vm->cur.type != TK_SEMI && vm->cur.type != TK_RBRACE && vm->cur.type != TK_EOF)
        js_next_tok(vm);
    if (vm->cur.type == TK_SEMI) js_next_tok(vm);
}

static void js_parse_stmt(js_vm_t* vm)
{
    if (++vm->steps > JS_MAX_STEPS || vm->returning) return;
    if (vm->cur.type == TK_SEMI) { js_next_tok(vm); return; }
    if (vm->cur.type == TK_LBRACE) { js_parse_block(vm); return; }

    if (js_tok_is(vm, "var") || js_tok_is(vm, "let") || js_tok_is(vm, "const"))
    {
        js_next_tok(vm);
        while (vm->cur.type == TK_IDENT)
        {
            char name[JS_NAME_LEN];
            js_tok_copy(&vm->cur, name, sizeof(name));
            js_next_tok(vm);
            js_val_t val = js_undef();
            if (vm->cur.type == TK_EQ) { js_next_tok(vm); val = js_parse_expr(vm); }
            js_var_set(vm, name, val, 1);
            if (vm->cur.type == TK_COMMA) js_next_tok(vm);
            else break;
        }
        if (vm->cur.type == TK_SEMI) js_next_tok(vm);
        return;
    }
    if (js_tok_is(vm, "function"))
    {
        js_next_tok(vm);
        char name[JS_NAME_LEN]; name[0] = '\0';
        if (vm->cur.type == TK_IDENT) { js_tok_copy(&vm->cur, name, sizeof(name)); js_next_tok(vm); }
        int32_t fi = (vm->func_count < JS_MAX_FUNCS) ? vm->func_count++ : -1;
        if (fi >= 0) { memset(&vm->funcs[fi], 0, sizeof(js_func_t)); vm->funcs[fi].used = 1; strncpy(vm->funcs[fi].name, name, JS_NAME_LEN - 1); }
        if (vm->cur.type == TK_LPAREN)
        {
            js_next_tok(vm);
            while (vm->cur.type != TK_RPAREN && vm->cur.type != TK_EOF)
            {
                if (vm->cur.type == TK_IDENT && fi >= 0 && vm->funcs[fi].param_count < 4)
                    js_tok_copy(&vm->cur, vm->funcs[fi].params[vm->funcs[fi].param_count++], JS_NAME_LEN);
                js_next_tok(vm);
                if (vm->cur.type == TK_COMMA) js_next_tok(vm);
            }
            if (vm->cur.type == TK_RPAREN) js_next_tok(vm);
        }
        if (vm->cur.type == TK_LBRACE)
        {
            const char* bst = vm->pos;
            int br = 1;
            while (vm->pos < vm->end && br > 0)
            {
                if (*vm->pos == '{') br++;
                else if (*vm->pos == '}') br--;
                vm->pos++;
            }
            if (fi >= 0)
            {
                vm->funcs[fi].body_start = bst;
                vm->funcs[fi].body_len = (uint32_t)((vm->pos - bst) > 0 ? (vm->pos - bst - 1) : 0);
            }
            js_next_tok(vm);
        }
        if (fi >= 0 && name[0]) { js_val_t fv = js_undef(); fv.type = JS_FUNC; fv.num = fi; js_var_set(vm, name, fv, 1); }
        return;
    }
    if (js_tok_is(vm, "return"))
    {
        js_next_tok(vm);
        vm->ret_val = (vm->cur.type != TK_SEMI && vm->cur.type != TK_RBRACE) ? js_parse_expr(vm) : js_undef();
        vm->returning = 1;
        if (vm->cur.type == TK_SEMI) js_next_tok(vm);
        return;
    }
    if (js_tok_is(vm, "if"))
    {
        js_next_tok(vm);
        if (vm->cur.type == TK_LPAREN) js_next_tok(vm);
        js_val_t cond = js_parse_expr(vm);
        if (vm->cur.type == TK_RPAREN) js_next_tok(vm);
        if (js_truthy(vm, cond))
        {
            js_parse_stmt(vm);
            if (js_tok_is(vm, "else")) { js_next_tok(vm); js_skip_stmt(vm); }
        }
        else
        {
            js_skip_stmt(vm);
            if (js_tok_is(vm, "else")) { js_next_tok(vm); js_parse_stmt(vm); }
        }
        return;
    }
    if (js_tok_is(vm, "try"))
    {
        js_next_tok(vm);
        js_parse_block(vm);
        if (js_tok_is(vm, "catch"))
        {
            js_next_tok(vm);
            if (vm->cur.type == TK_LPAREN) { while (vm->cur.type != TK_RPAREN && vm->cur.type != TK_EOF) js_next_tok(vm); js_next_tok(vm); }
            js_skip_stmt(vm);
        }
        return;
    }
    if (js_tok_is(vm, "break"))
    {
        js_next_tok(vm);
        vm->breaking = 1;
        if (vm->cur.type == TK_SEMI) js_next_tok(vm);
        return;
    }
    if (js_tok_is(vm, "continue"))
    {
        js_next_tok(vm);
        vm->continuing = 1;
        if (vm->cur.type == TK_SEMI) js_next_tok(vm);
        return;
    }
    if (js_tok_is(vm, "async"))
    {
        js_next_tok(vm);
        js_parse_stmt(vm);
        return;
    }
    if (js_tok_is(vm, "class"))
    {
        js_next_tok(vm);
        char cname[JS_NAME_LEN]; cname[0] = '\0';
        if (vm->cur.type == TK_IDENT) { js_tok_copy(&vm->cur, cname, sizeof(cname)); js_next_tok(vm); }
        if (js_tok_is(vm, "extends")) { js_next_tok(vm); if (vm->cur.type == TK_IDENT) js_next_tok(vm); }
        int32_t ctor_fi = -1;
        if (vm->cur.type == TK_LBRACE)
        {
            js_next_tok(vm);
            while (vm->cur.type != TK_RBRACE && vm->cur.type != TK_EOF)
            {
                if (vm->cur.type == TK_IDENT)
                {
                    char mname[JS_NAME_LEN];
                    js_tok_copy(&vm->cur, mname, sizeof(mname));
                    js_next_tok(vm);
                    int32_t fi = (vm->func_count < JS_MAX_FUNCS) ? vm->func_count++ : -1;
                    if (fi >= 0)
                    {
                        memset(&vm->funcs[fi], 0, sizeof(js_func_t));
                        vm->funcs[fi].used = 1;
                        strncpy(vm->funcs[fi].name, mname, JS_NAME_LEN - 1);
                    }
                    if (vm->cur.type == TK_LPAREN)
                    {
                        js_next_tok(vm);
                        while (vm->cur.type != TK_RPAREN && vm->cur.type != TK_EOF)
                        {
                            if (vm->cur.type == TK_IDENT && fi >= 0 && vm->funcs[fi].param_count < 4)
                                js_tok_copy(&vm->cur, vm->funcs[fi].params[vm->funcs[fi].param_count++], JS_NAME_LEN);
                            js_next_tok(vm);
                            if (vm->cur.type == TK_COMMA) js_next_tok(vm);
                        }
                        if (vm->cur.type == TK_RPAREN) js_next_tok(vm);
                    }
                    if (vm->cur.type == TK_LBRACE)
                    {
                        const char* bst = vm->pos;
                        int br = 1;
                        while (vm->pos < vm->end && br > 0)
                        {
                            if (*vm->pos == '{') br++;
                            else if (*vm->pos == '}') br--;
                            vm->pos++;
                        }
                        if (fi >= 0)
                        {
                            vm->funcs[fi].body_start = bst;
                            vm->funcs[fi].body_len = (uint32_t)((vm->pos - bst) > 0 ? (vm->pos - bst - 1) : 0);
                        }
                        js_next_tok(vm);
                    }
                    if (strcmp(mname, "constructor") == 0) ctor_fi = fi;
                }
                else
                {
                    js_next_tok(vm);
                }
            }
            if (vm->cur.type == TK_RBRACE) js_next_tok(vm);
        }
        if (cname[0] != '\0')
        {
            if (ctor_fi < 0 && vm->func_count < JS_MAX_FUNCS)
            {
                ctor_fi = vm->func_count++;
                memset(&vm->funcs[ctor_fi], 0, sizeof(js_func_t));
                vm->funcs[ctor_fi].used = 1;
                strncpy(vm->funcs[ctor_fi].name, cname, JS_NAME_LEN - 1);
            }
            if (ctor_fi >= 0)
            {
                js_val_t cv = js_undef(); cv.type = JS_FUNC; cv.num = ctor_fi;
                js_var_set(vm, cname, cv, 1);
            }
        }
        return;
    }
    if (js_tok_is(vm, "while"))
    {
        js_next_tok(vm);
        const char* cond_pos = vm->pos;
        js_tok_t    cond_cur = vm->cur;
        int32_t     iters = 0;
        const char* after_pos = NULL;
        js_tok_t    after_cur = vm->cur;
        while (iters++ < 256 && vm->steps <= JS_MAX_STEPS && !vm->returning)
        {
            vm->pos = cond_pos; vm->cur = cond_cur;
            if (vm->cur.type == TK_LPAREN) js_next_tok(vm);
            js_val_t cond = js_parse_expr(vm);
            if (vm->cur.type == TK_RPAREN) js_next_tok(vm);
            if (!js_truthy(vm, cond))
            {
                js_skip_stmt(vm);
                after_pos = vm->pos; after_cur = vm->cur;
                break;
            }
            vm->breaking = 0; vm->continuing = 0;
            js_parse_stmt(vm);
            after_pos = vm->pos; after_cur = vm->cur;
            if (vm->breaking) { vm->breaking = 0; break; }
            vm->continuing = 0;
        }
        if (after_pos != NULL) { vm->pos = after_pos; vm->cur = after_cur; }
        return;
    }
    if (js_tok_is(vm, "for"))
    {
        js_next_tok(vm);
        if (vm->cur.type != TK_LPAREN) { js_skip_stmt(vm); return; }
        js_next_tok(vm);
        vm->scope++;
        int32_t saved_vc = vm->var_count;
        /* init */
        if (vm->cur.type != TK_SEMI) js_parse_stmt(vm);
        else js_next_tok(vm);
        const char* cond_pos = vm->pos;
        js_tok_t    cond_cur = vm->cur;
        /* cond kismini atlayip step baslangicini bul */
        while (vm->cur.type != TK_SEMI && vm->cur.type != TK_RPAREN && vm->cur.type != TK_EOF)
            js_next_tok(vm);
        if (vm->cur.type == TK_SEMI) js_next_tok(vm);
        const char* step_pos = vm->pos;
        js_tok_t    step_cur = vm->cur;
        /* step kismini atlayip body baslangicini bul */
        while (vm->cur.type != TK_RPAREN && vm->cur.type != TK_EOF)
            js_next_tok(vm);
        if (vm->cur.type == TK_RPAREN) js_next_tok(vm);
        const char* body_pos = vm->pos;
        js_tok_t    body_cur = vm->cur;
        const char* after_pos = body_pos;
        js_tok_t    after_cur = body_cur;

        int32_t iters = 0;
        while (iters++ < 256 && vm->steps <= JS_MAX_STEPS && !vm->returning)
        {
            vm->pos = cond_pos; vm->cur = cond_cur;
            int ok = 1;
            if (vm->cur.type != TK_SEMI && vm->cur.type != TK_RPAREN)
                ok = js_truthy(vm, js_parse_expr(vm));
            if (!ok)
            {
                vm->pos = body_pos; vm->cur = body_cur;
                js_skip_stmt(vm);
                after_pos = vm->pos; after_cur = vm->cur;
                break;
            }
            vm->pos = body_pos; vm->cur = body_cur;
            vm->breaking = 0; vm->continuing = 0;
            js_parse_stmt(vm);
            after_pos = vm->pos; after_cur = vm->cur;
            if (vm->breaking) { vm->breaking = 0; break; }
            vm->continuing = 0;
            vm->pos = step_pos; vm->cur = step_cur;
            if (vm->cur.type != TK_RPAREN) (void)js_parse_expr(vm);
        }
        vm->var_count = saved_vc;
        vm->scope--;
        vm->pos = after_pos; vm->cur = after_cur;
        return;
    }

    (void)js_parse_expr(vm);
    if (vm->cur.type == TK_SEMI) js_next_tok(vm);
}

static js_val_t js_call_func(js_vm_t* vm, int32_t fn_idx, js_val_t* args, int32_t argc)
{
    if (fn_idx < 0 || fn_idx >= vm->func_count || vm->depth >= JS_MAX_DEPTH) return js_undef();
    js_func_t* f = &vm->funcs[fn_idx];

    const char* s_src = vm->src;
    const char* s_end = vm->end;
    const char* s_pos = vm->pos;
    js_tok_t    s_cur = vm->cur;
    int32_t     s_ret = vm->returning;
    js_val_t    s_rv  = vm->ret_val;
    int32_t     s_vc  = vm->var_count;

    vm->depth++;
    vm->scope++;
    for (int32_t i = 0; i < f->param_count; i++)
        js_var_set(vm, f->params[i], (i < argc) ? args[i] : js_undef(), 1);

    vm->src = f->body_start;
    vm->end = f->body_start + f->body_len;
    vm->pos = f->body_start;
    vm->returning = 0;
    vm->ret_val = js_undef();
    js_next_tok(vm);

    if (f->is_arrow)
    {
        js_val_t v = js_undef();
        while (vm->cur.type != TK_EOF && !vm->returning && vm->steps <= JS_MAX_STEPS)
        {
            if (js_tok_is(vm, "var") || js_tok_is(vm, "let") || js_tok_is(vm, "const") ||
                js_tok_is(vm, "if") || js_tok_is(vm, "return"))
                js_parse_stmt(vm);
            else
            {
                v = js_parse_expr(vm);
                if (vm->cur.type == TK_SEMI) js_next_tok(vm);
            }
        }
        if (!vm->returning) vm->ret_val = v;
    }
    else
    {
        while (vm->cur.type != TK_EOF && !vm->returning && vm->steps <= JS_MAX_STEPS)
            js_parse_stmt(vm);
    }

    js_val_t res = vm->ret_val;
    vm->var_count = s_vc;
    vm->scope--;
    vm->depth--;
    vm->src = s_src; vm->end = s_end; vm->pos = s_pos; vm->cur = s_cur;
    vm->returning = s_ret; vm->ret_val = s_rv;
    return res;
}

static void js_drain_microtasks(js_vm_t* vm)
{
    int guard = 0;
    while (vm->mt_head < vm->mt_tail && guard++ < JS_MAX_MICROTASKS)
    {
        js_microtask_t m = vm->mtasks[vm->mt_head % JS_MAX_MICROTASKS];
        vm->mt_head++;
        js_val_t res = js_call_func(vm, m.fn_idx, &m.arg, 1);
        if (m.next_prom >= 0) js_promise_settle(vm, m.next_prom, 1, res);
    }
}

static void js_init_globals(js_vm_t* vm)
{
    vm->obj_document = js_obj_new(vm);
    vm->obj_window = js_obj_new(vm);
    vm->obj_console = js_obj_new(vm);
    vm->obj_custom_el = js_obj_new(vm);
    vm->obj_promise = js_obj_new(vm);
    vm->obj_json = js_obj_new(vm);

    js_obj_set(vm, vm->obj_document, "createElement",  js_native(JS_NAT_DOC_CREATE_ELEMENT));
    js_obj_set(vm, vm->obj_document, "createTextNode", js_native(JS_NAT_DOC_CREATE_TEXT));
    js_obj_set(vm, vm->obj_document, "getElementById", js_native(JS_NAT_DOC_GET_BY_ID));
    js_obj_set(vm, vm->obj_document, "querySelector",  js_native(JS_NAT_DOC_QUERY_SEL));

    js_obj_set(vm, vm->obj_custom_el, "define", js_native(JS_NAT_CUST_DEFINE));
    js_obj_set(vm, vm->obj_custom_el, "get",    js_native(JS_NAT_CUST_GET));

    js_obj_set(vm, vm->obj_promise, "resolve", js_native(JS_NAT_PROM_RESOLVE));
    js_obj_set(vm, vm->obj_promise, "reject",  js_native(JS_NAT_PROM_REJECT));

    js_obj_set(vm, vm->obj_json, "parse", js_native(JS_NAT_JSON_PARSE));
    js_obj_set(vm, vm->obj_console, "log", js_native(JS_NAT_CONSOLE_LOG));

    js_val_t vdoc = { JS_OBJ, vm->obj_document, 0, 0 };
    js_val_t vwin = { JS_OBJ, vm->obj_window, 0, 0 };
    js_val_t vcon = { JS_OBJ, vm->obj_console, 0, 0 };
    js_val_t vcel = { JS_OBJ, vm->obj_custom_el, 0, 0 };
    js_val_t vprm = { JS_OBJ, vm->obj_promise, 0, 0 };
    js_val_t vjsn = { JS_OBJ, vm->obj_json, 0, 0 };

    js_obj_set(vm, vm->obj_window, "document", vdoc);
    js_obj_set(vm, vm->obj_window, "customElements", vcel);
    js_obj_set(vm, vm->obj_window, "Promise", vprm);
    js_obj_set(vm, vm->obj_window, "JSON", vjsn);
    js_obj_set(vm, vm->obj_window, "fetch", js_native(JS_NAT_FETCH));

    js_var_set(vm, "document", vdoc, 1);
    js_var_set(vm, "window", vwin, 1);
    js_var_set(vm, "console", vcon, 1);
    js_var_set(vm, "customElements", vcel, 1);
    js_var_set(vm, "Promise", vprm, 1);
    js_var_set(vm, "JSON", vjsn, 1);
    js_var_set(vm, "fetch", js_native(JS_NAT_FETCH), 1);
}

static void js_exec_buf(js_vm_t* vm, const char* src, uint32_t len)
{
    vm->src = src;
    vm->end = src + len;
    vm->pos = src;
    vm->steps = 0;
    vm->depth = 0;
    vm->returning = 0;
    js_next_tok(vm);
    while (vm->cur.type != TK_EOF && vm->steps <= JS_MAX_STEPS)
        js_parse_stmt(vm);
    js_drain_microtasks(vm);
}

int be_js_eval(be_engine_t* eng, const char* src, uint32_t len)
{
    if (!eng || !src || len == 0) return 0;
    js_vm_t* vm = (js_vm_t*)kmalloc(sizeof(js_vm_t));
    if (!vm) return -1;
    memset(vm, 0, sizeof(js_vm_t));
    vm->eng = eng;
    js_init_globals(vm);
    js_exec_buf(vm, src, len);
    int errs = vm->had_error;
    kfree(vm);
    return errs;
}

int be_js_run_all(be_engine_t* eng)
{
    if (!eng || !eng->js_enabled || eng->script_count <= 0) return 0;
    js_vm_t* vm = (js_vm_t*)kmalloc(sizeof(js_vm_t));
    if (!vm) return -1;
    memset(vm, 0, sizeof(js_vm_t));
    vm->eng = eng;
    js_init_globals(vm);

    for (int32_t i = 0; i < eng->script_count; i++)
    {
        const char* s = eng->script_pool + eng->script_offsets[i];
        uint32_t sl = eng->script_lens[i];
        if (sl == 0) continue;
        js_exec_buf(vm, s, sl);
        eng->js_scripts_run++;
        if (vm->had_error) eng->js_errors++;
    }
    kfree(vm);
    return eng->js_scripts_run;
}

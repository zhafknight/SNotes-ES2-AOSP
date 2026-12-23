/*
 * GLSL ES 3.00 -> GLSL ES 1.00 translator for the S Pen renderer.
 *
 * Works on a token stream: every token keeps its original text unless a
 * rule sets a replacement or an insertion, then the stream is re-emitted.
 * Covers the subset the S Pen shaders use: in/out/layout/interpolation
 * qualifiers, fragment outputs, texture()/textureSize(), std140 uniform
 * blocks (flattened, float arrays packed into vec4), const array
 * constructors, uniform-bounded loops and round()/trunc().
 */
#include "xlate.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { T_WS, T_ID, T_NUM, T_PUNCT, T_PP };

typedef struct {
    int type;
    const char *s;
    int len;
} tok;

typedef struct {
    char *buf;
    size_t len, cap;
} sbuf;

static void sb_put(sbuf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        b->cap = (b->len + n + 1) * 2;
        b->buf = realloc(b->buf, b->cap);
    }
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = 0;
}

static void sb_puts(sbuf *b, const char *s) { sb_put(b, s, strlen(s)); }

static void sb_printf(sbuf *b, const char *fmt, ...)
{
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n > 0)
        sb_put(b, tmp, n < (int)sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1);
}

typedef struct {
    char name[SN_NAME];
    int size;
    int packed;
} arrinfo;

typedef struct {
    const char *in;
    int fragment, fs_highp;
    tok *t;
    int n;
    char **repl;
    char **ins_before;
    char **ins_after;
    sn_xlate *x;
    char outname[SN_NAME];
    char outtype[SN_NAME];
    int main_name, main_close;
    char inst[SN_MAX_BLOCKS][SN_NAME];
    int ninst;
    arrinfo arr[64];
    int narr;
    char cints[32][SN_NAME];
    int ncints;
    sbuf inits;
    int need_round, need_trunc, need_deriv;
    int need_kill;
    int first_fn;
    int main_brace;
    int err;
} ctx;

static int is_id_start(int c) { return isalpha(c) || c == '_'; }
static int is_id(int c) { return isalnum(c) || c == '_'; }

static int tokenize(ctx *c)
{
    const char *p = c->in;
    int cap = 256, n = 0;
    tok *t = malloc(sizeof(tok) * cap);
    int line_start = 1;
    while (*p) {
        if (n + 1 >= cap) {
            cap *= 2;
            t = realloc(t, sizeof(tok) * cap);
        }
        const char *s = p;
        int type;
        if (*p == '#' && line_start) {
            while (*p && *p != '\n')
                p++;
            type = T_PP;
        } else if (isspace((unsigned char)*p)) {
            while (*p && isspace((unsigned char)*p)) {
                if (*p == '\n')
                    line_start = 1;
                p++;
            }
            t[n++] = (tok){ T_WS, s, (int)(p - s) };
            continue;
        } else if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n')
                p++;
            type = T_WS;
        } else if (p[0] == '/' && p[1] == '*') {
            const char *e = strstr(p + 2, "*/");
            p = e ? e + 2 : p + strlen(p);
            type = T_WS;
        } else if (is_id_start((unsigned char)*p)) {
            while (is_id((unsigned char)*p))
                p++;
            type = T_ID;
        } else if (isdigit((unsigned char)*p) || (*p == '.' && isdigit((unsigned char)p[1]))) {
            while (is_id((unsigned char)*p) || *p == '.' ||
                   ((*p == '+' || *p == '-') && (p[-1] == 'e' || p[-1] == 'E')))
                p++;
            type = T_NUM;
        } else {
            static const char *ops[] = { "<<=", ">>=", "++", "--", "<=", ">=", "==", "!=", "&&", "||",
                                         "^^", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>" };
            int l = 1;
            for (size_t k = 0; k < sizeof(ops) / sizeof(ops[0]); k++)
                if (!strncmp(p, ops[k], strlen(ops[k]))) {
                    l = strlen(ops[k]);
                    break;
                }
            p += l;
            type = T_PUNCT;
        }
        line_start = 0;
        t[n++] = (tok){ type, s, (int)(p - s) };
    }
    c->t = t;
    c->n = n;
    return n;
}

static int teq(const ctx *c, int i, const char *s)
{
    return i >= 0 && i < c->n && c->t[i].len == (int)strlen(s) && !strncmp(c->t[i].s, s, c->t[i].len);
}

static int nsig(const ctx *c, int i)
{
    while (i < c->n && c->t[i].type == T_WS)
        i++;
    return i;
}

static void tcopy(const ctx *c, int i, char *dst, size_t cap)
{
    size_t l = (size_t)c->t[i].len < cap - 1 ? (size_t)c->t[i].len : cap - 1;
    memcpy(dst, c->t[i].s, l);
    dst[l] = 0;
}

static void set_repl(ctx *c, int i, const char *s)
{
    free(c->repl[i]);
    c->repl[i] = strdup(s);
}

static void add_ins(char **slot, const char *s)
{
    size_t a = *slot ? strlen(*slot) : 0, b = strlen(s);
    *slot = realloc(*slot, a + b + 1);
    memcpy(*slot + a, s, b + 1);
}

static void clear_range(ctx *c, int a, int b)
{
    for (int i = a; i <= b; i++)
        set_repl(c, i, "");
}

/* index of matching closer for the opener at i, or -1 */
static int match(const ctx *c, int i)
{
    char open = c->t[i].s[0], close = open == '(' ? ')' : open == '[' ? ']' : '}';
    int d = 0;
    for (int k = i; k < c->n; k++) {
        if (c->t[k].type != T_PUNCT || c->t[k].len != 1)
            continue;
        if (c->t[k].s[0] == open)
            d++;
        else if (c->t[k].s[0] == close && --d == 0)
            return k;
    }
    return -1;
}

static void range_text(const ctx *c, int a, int b, sbuf *out)
{
    for (int i = a; i <= b; i++)
        if (c->repl[i])
            sb_puts(out, c->repl[i]);
        else
            sb_put(out, c->t[i].s, c->t[i].len);
}

static arrinfo *find_arr(ctx *c, const char *name)
{
    for (int i = 0; i < c->narr; i++)
        if (!strcmp(c->arr[i].name, name))
            return &c->arr[i];
    return NULL;
}

static void add_arr(ctx *c, const char *name, int size, int packed)
{
    if (c->narr < 64 && !find_arr(c, name)) {
        snprintf(c->arr[c->narr].name, SN_NAME, "%s", name);
        c->arr[c->narr].size = size;
        c->arr[c->narr].packed = packed;
        c->narr++;
    }
}

static int type_of(const char *s, int *size, int *align)
{
    static const struct { const char *n; int t, size, align; } tbl[] = {
        { "float", SN_T_FLOAT, 4, 4 }, { "vec2", SN_T_VEC2, 8, 8 },   { "vec3", SN_T_VEC3, 12, 16 },
        { "vec4", SN_T_VEC4, 16, 16 }, { "int", SN_T_INT, 4, 4 },     { "bool", SN_T_INT, 4, 4 },
        { "mat4", SN_T_MAT4, 64, 16 },
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); i++)
        if (!strcmp(s, tbl[i].n)) {
            *size = tbl[i].size;
            *align = tbl[i].align;
            return tbl[i].t;
        }
    return 0;
}

static int is_qual(const char *s)
{
    static const char *q[] = { "lowp", "mediump", "highp", NULL };
    for (int i = 0; q[i]; i++)
        if (!strcmp(s, q[i]))
            return 1;
    return 0;
}

/* layout(std140) uniform Name { members } [inst]; spanning [a, end] */
static int do_block(ctx *c, int a, int name_i, int brace, int *end_out)
{
    sn_xlate *x = c->x;
    int close = match(c, brace);
    if (close < 0 || x->nblock >= SN_MAX_BLOCKS)
        return -1;
    sn_block *b = &x->block[x->nblock++];
    memset(b, 0, sizeof(*b));
    tcopy(c, name_i, b->name, SN_NAME);
    sbuf g = { 0 };
    int off = 0;
    int i = nsig(c, brace + 1);
    while (i < close) {
        char ty[SN_NAME], nm[SN_NAME], prec[16] = "";
        if (c->t[i].type != T_ID)
            return -1;
        tcopy(c, i, ty, sizeof(ty));
        if (is_qual(ty)) {
            snprintf(prec, sizeof(prec), "%s ", ty);
            i = nsig(c, i + 1);
            tcopy(c, i, ty, sizeof(ty));
        }
        int size, align, type = type_of(ty, &size, &align);
        i = nsig(c, i + 1);
        if (!type || c->t[i].type != T_ID || b->nmem >= SN_MAX_MEMBERS)
            return -1;
        tcopy(c, i, nm, sizeof(nm));
        i = nsig(c, i + 1);
        int count = 0;
        if (teq(c, i, "[")) {
            int k = nsig(c, i + 1);
            count = atoi(c->t[k].s);
            i = nsig(c, match(c, i) + 1);
            align = 16;
        }
        if (!teq(c, i, ";"))
            return -1;
        i = nsig(c, i + 1);

        sn_member *m = &b->mem[b->nmem++];
        snprintf(m->name, SN_NAME, "%s", nm);
        m->type = type;
        m->count = count ? count : 1;
        off = (off + align - 1) / align * align;
        m->offset = off;
        m->stride = count ? (size + 15) / 16 * 16 : size;
        off += count ? m->stride * count : size;
        if (count && type == SN_T_FLOAT) {
            int v = (count + 3) / 4;
            m->packed = 1;
            snprintf(m->glname, sizeof(m->glname), "_snp_%s[0]", nm);
            sb_printf(&g, "uniform %svec4 _snp_%s[%d]; ", prec, nm, v);
            add_arr(c, nm, count, 1);
        } else if (count) {
            snprintf(m->glname, sizeof(m->glname), "%s[0]", nm);
            sb_printf(&g, "uniform %s%s %s[%d]; ", prec, ty, nm, count);
            add_arr(c, nm, count, 0);
        } else {
            snprintf(m->glname, sizeof(m->glname), "%s", nm);
            sb_printf(&g, "uniform %s%s %s; ", prec, ty, nm);
        }
    }
    int e = nsig(c, close + 1);
    if (c->t[e].type == T_ID && c->ninst < SN_MAX_BLOCKS) {
        tcopy(c, e, c->inst[c->ninst++], SN_NAME);
        e = nsig(c, e + 1);
    }
    if (!teq(c, e, ";"))
        return -1;
    clear_range(c, a, e);
    set_repl(c, a, g.buf ? g.buf : "");
    free(g.buf);
    *end_out = e;
    return 0;
}

/* const T NAME[N] = T[N](a, b, ...);  ->  T NAME[N];  + init in main */
static int do_const_array(ctx *c, int a, int end)
{
    int k = a, cnst = -1, eq = -1;
    for (int i = a; i < end; i++) {
        if (teq(c, i, "const") && cnst < 0)
            cnst = i;
        if (teq(c, i, "=")) {
            eq = i;
            break;
        }
    }
    if (eq < 0)
        return 0;
    int lb = -1;
    for (int i = a; i < eq; i++)
        if (teq(c, i, "["))
            lb = i;
    int ctor = nsig(c, eq + 1);
    int ctor_lb = nsig(c, ctor + 1);
    if (lb < 0 || !teq(c, ctor_lb, "["))
        return 0;
    int lp = nsig(c, match(c, ctor_lb) + 1);
    if (!teq(c, lp, "("))
        return 0;
    int rp = match(c, lp);
    char name[SN_NAME];
    for (k = lb - 1; k > a && c->t[k].type == T_WS; k--)
        ;
    tcopy(c, k, name, sizeof(name));

    int count = 0, d = 0, start = nsig(c, lp + 1);
    for (int i = lp + 1; i <= rp; i++) {
        int top = d == 0 && (teq(c, i, ",") || i == rp);
        if (teq(c, i, "(") || teq(c, i, "["))
            d++;
        else if ((teq(c, i, ")") || teq(c, i, "]")) && i != rp)
            d--;
        if (top) {
            sb_printf(&c->inits, " %s[%d] = ", name, count);
            range_text(c, start, i - 1, &c->inits);
            sb_puts(&c->inits, ";");
            count++;
            start = i + 1;
        }
    }
    sbuf decl = { 0 };
    range_text(c, cnst >= 0 ? cnst + 1 : a, lb - 1, &decl);
    sb_printf(&decl, "[%d]", count);
    clear_range(c, a, end - 1);
    set_repl(c, a, decl.buf);
    free(decl.buf);
    add_arr(c, name, count, 0);
    return 1;
}

static void do_decl(ctx *c, int a, int end)
{
    int i = nsig(c, a), loc = -1;
    if (teq(c, i, "precision")) {
        return;
    }
    if (teq(c, i, "layout")) {
        int lp = nsig(c, i + 1), rp = match(c, lp);
        for (int k = lp; k < rp; k++)
            if (teq(c, k, "location")) {
                int v = nsig(c, nsig(c, k + 1) + 1);
                loc = atoi(c->t[v].s);
            }
        clear_range(c, i, rp);
        i = nsig(c, rp + 1);
    }
    int storage = -1;
    for (int k = i; k < end; k = nsig(c, k + 1)) {
        if (teq(c, k, "smooth") || teq(c, k, "flat") || teq(c, k, "centroid") || teq(c, k, "invariant")) {
            set_repl(c, k, "");
            continue;
        }
        if (teq(c, k, "in") || teq(c, k, "out")) {
            storage = k;
            continue;
        }
        break;
    }
    /* last identifier before ';' or '[' or '=' is the variable name */
    char name[SN_NAME] = "";
    int arr = -1;
    for (int k = i; k < end; k++) {
        if (teq(c, k, "=") )
            break;
        if (teq(c, k, "[")) {
            arr = k;
            break;
        }
        if (c->t[k].type == T_ID)
            tcopy(c, k, name, sizeof(name));
    }
    if (arr >= 0) {
        int v = nsig(c, arr + 1);
        if (c->t[v].type == T_NUM)
            add_arr(c, name, atoi(c->t[v].s), 0);
    }
    if (storage >= 0) {
        int out = teq(c, storage, "out");
        if (out && c->fragment) {
            snprintf(c->outname, sizeof(c->outname), "%s", name);
            int ty = -1;
            for (int k = nsig(c, storage + 1); k < end; k = nsig(c, k + 1))
                if (c->t[k].type == T_ID) {
                    char w[SN_NAME];
                    tcopy(c, k, w, sizeof(w));
                    if (!is_qual(w)) {
                        ty = k;
                        break;
                    }
                }
            if (ty >= 0)
                tcopy(c, ty, c->outtype, sizeof(c->outtype));
            clear_range(c, a, end);
            if (strcmp(c->outtype, "vec4")) {
                char d[SN_NAME * 2];
                snprintf(d, sizeof(d), "%s _sn_out;", c->outtype);
                set_repl(c, a, d);
            }
            return;
        }
        set_repl(c, storage, out ? "varying" : c->fragment ? "varying" : "attribute");
        if (!out && !c->fragment && loc >= 0 && c->x->nattr < SN_MAX_ATTR) {
            snprintf(c->x->attr[c->x->nattr].name, SN_NAME, "%s", name);
            c->x->attr[c->x->nattr].loc = loc;
            c->x->nattr++;
        }
        return;
    }
    if (teq(c, i, "const")) {
        int ty = nsig(c, i + 1);
        if (teq(c, ty, "int")) {
            if (c->ncints < 32)
                snprintf(c->cints[c->ncints++], SN_NAME, "%s", name);
        }
        do_const_array(c, a, end);
    }
}

static int is_const_bound(ctx *c, int a, int b)
{
    a = nsig(c, a);
    if (nsig(c, a + 1) <= b)
        return 0;
    if (c->t[a].type == T_NUM)
        return 1;
    if (c->t[a].type == T_ID) {
        char n[SN_NAME];
        tcopy(c, a, n, sizeof(n));
        for (int i = 0; i < c->ncints; i++)
            if (!strcmp(c->cints[i], n))
                return 1;
    }
    return 0;
}

static void do_for(ctx *c, int f)
{
    int lp = nsig(c, f + 1);
    if (!teq(c, lp, "("))
        return;
    int rp = match(c, lp);
    int s1 = -1, s2 = -1;
    for (int k = lp + 1; k < rp; k++)
        if (teq(c, k, ";")) {
            if (s1 < 0)
                s1 = k;
            else {
                s2 = k;
                break;
            }
        }
    if (s2 < 0)
        return;
    int var = nsig(c, s1 + 1), op = nsig(c, var + 1), bnd = nsig(c, op + 1);
    if (c->t[var].type != T_ID || !(teq(c, op, "<") || teq(c, op, "<=")))
        return;
    if (is_const_bound(c, bnd, s2 - 1))
        return;
    int body = nsig(c, rp + 1);
    if (!teq(c, body, "{")) {
        snprintf(c->x->err, sizeof(c->x->err), "unbraced loop with non-constant bound");
        c->err = 1;
        return;
    }
    int bend = match(c, body);
    int maxn = 0;
    for (int k = body; k < bend; k++)
        if (c->t[k].type == T_ID && teq(c, nsig(c, k + 1), "[")) {
            char n[SN_NAME];
            tcopy(c, k, n, sizeof(n));
            arrinfo *ai = find_arr(c, n);
            if (ai && (!maxn || ai->size < maxn))
                maxn = ai->size;
        }
    if (!maxn)
        maxn = 64;
    char v[SN_NAME];
    tcopy(c, var, v, sizeof(v));
    sbuf bound = { 0 }, ins = { 0 };
    range_text(c, bnd, s2 - 1, &bound);
    char num[16];
    snprintf(num, sizeof(num), "%d", teq(c, op, "<") ? maxn : maxn - 1);
    clear_range(c, bnd, s2 - 1);
    set_repl(c, bnd, num);
    sb_printf(&ins, " if (%s %s (%s)) break;", v, teq(c, op, "<") ? ">=" : ">", bound.buf);
    add_ins(&c->ins_after[body], ins.buf);
    free(bound.buf);
    free(ins.buf);
}

static void body_rules(ctx *c, int a, int b)
{
    for (int i = a; i <= b; i++) {
        if (c->repl[i] || c->t[i].type != T_ID)
            continue;
        char n[SN_NAME];
        tcopy(c, i, n, sizeof(n));
        int nx = nsig(c, i + 1);
        if (!strcmp(n, "texture") && teq(c, nx, "(")) {
            set_repl(c, i, "texture2D");
        } else if (!strcmp(n, "textureSize") && teq(c, nx, "(")) {
            int s = nsig(c, nx + 1), e = match(c, nx);
            char sn[SN_NAME], r[SN_NAME * 2];
            tcopy(c, s, sn, sizeof(sn));
            snprintf(r, sizeof(r), "ivec2(_sn_ts_%s)", sn);
            clear_range(c, i, e);
            set_repl(c, i, r);
            int have = 0;
            for (int k = 0; k < c->x->nts; k++)
                have |= !strcmp(c->x->ts[k], sn);
            if (!have && c->x->nts < SN_MAX_TS)
                snprintf(c->x->ts[c->x->nts++], SN_NAME, "%s", sn);
            i = e;
        } else if (!strcmp(n, "round") || !strcmp(n, "roundEven")) {
            set_repl(c, i, "_sn_round");
            c->need_round = 1;
        } else if (!strcmp(n, "trunc")) {
            set_repl(c, i, "_sn_trunc");
            c->need_trunc = 1;
        } else if (!strcmp(n, "discard") && c->fragment) {
            /* Mesa lima (Mali-400) miscompiles shaders with discard inside control flow:
             * record the kill and discard once at the end of main (see wrapper below).
             * The flag is a float: a bool flag crashes lima's ppir compiler. */
            set_repl(c, i, "_sn_kill = 1.0");
            c->need_kill = 1;
        } else if (!strcmp(n, "dFdx") || !strcmp(n, "dFdy") || !strcmp(n, "fwidth")) {
            c->need_deriv = 1;
        } else if (!strcmp(n, "highp") && c->fragment && !c->fs_highp) {
            set_repl(c, i, "mediump");
        } else if (c->outname[0] && !strcmp(n, c->outname)) {
            set_repl(c, i, strcmp(c->outtype, "vec4") ? "_sn_out" : "gl_FragColor");
        } else if (!strcmp(n, "for")) {
            do_for(c, i);
        } else {
            for (int k = 0; k < c->ninst; k++)
                if (!strcmp(n, c->inst[k]) && teq(c, nx, ".")) {
                    set_repl(c, i, "");
                    set_repl(c, nx, "");
                }
            arrinfo *ai = find_arr(c, n);
            if (ai && ai->packed && teq(c, nx, "[")) {
                int e = match(c, nx);
                sbuf ex = { 0 }, r = { 0 };
                body_rules(c, nx + 1, e - 1);
                range_text(c, nx + 1, e - 1, &ex);
                char pn[SN_NAME + 8];
                snprintf(pn, sizeof(pn), "_snp_%s", n);
                set_repl(c, i, pn);
                set_repl(c, nx, "[(");
                sb_printf(&r, ")/4][(%s)-4*((%s)/4)]", ex.buf, ex.buf);
                set_repl(c, e, r.buf);
                free(ex.buf);
                free(r.buf);
                i = e;
            }
        }
    }
}

static void structure(ctx *c)
{
    int i = 0;
    while (i < c->n) {
        tok *t = &c->t[i];
        if (t->type == T_WS) {
            i++;
            continue;
        }
        if (t->type == T_PP) {
            if (t->len >= 8 && !strncmp(t->s, "#version", 8))
                set_repl(c, i, "");
            i++;
            continue;
        }
        int j = i, paren = 0;
        for (; j < c->n; j++) {
            if (teq(c, j, "(") || teq(c, j, "["))
                paren++;
            else if (teq(c, j, ")") || teq(c, j, "]"))
                paren--;
            else if (!paren && (teq(c, j, ";") || teq(c, j, "{")))
                break;
        }
        if (j >= c->n)
            break;
        if (teq(c, j, "{")) {
            int u = -1;
            for (int k = i; k < j; k++)
                if (teq(c, k, "uniform"))
                    u = k;
            if (u >= 0) {
                int name = nsig(c, u + 1), end;
                if (do_block(c, i, name, j, &end) < 0) {
                    snprintf(c->x->err, sizeof(c->x->err), "unsupported uniform block");
                    c->err = 1;
                    return;
                }
                i = end + 1;
                continue;
            }
            if (c->first_fn < 0)
                c->first_fn = i;
            int fn = -1;
            for (int k = i; k < j; k++)
                if (teq(c, k, "("))
                    break;
                else if (c->t[k].type == T_ID)
                    fn = k;
            int close = match(c, j);
            if (close < 0)
                break;
            if (fn >= 0 && teq(c, fn, "main")) {
                c->main_brace = j;
                c->main_name = fn;
                c->main_close = close;
            }
            body_rules(c, i, close);
            i = close + 1;
            continue;
        }
        do_decl(c, i, j);
        body_rules(c, i, j);
        i = j + 1;
    }
}

int sn_translate(const char *in, int fragment, int fs_highp, sn_xlate *x)
{
    memset(x, 0, sizeof(*x));
    ctx c = { .in = in, .fragment = fragment, .fs_highp = fs_highp, .x = x, .first_fn = -1, .main_brace = -1 };
    tokenize(&c);
    c.repl = calloc(c.n + 1, sizeof(char *));
    c.ins_before = calloc(c.n + 1, sizeof(char *));
    c.ins_after = calloc(c.n + 1, sizeof(char *));
    for (int i = 0; i < c.n; i++)
        if (c.t[i].type == T_PP && c.t[i].len >= 8 && !strncmp(c.t[i].s, "#version", 8)) {
            const char *v = c.t[i].s + 8;
            while (*v == ' ')
                v++;
            x->es3 = !strncmp(v, "300", 3);
        }

    if (x->es3 || (fragment && (!fs_highp || strstr(in, "discard"))))
        structure(&c);

    sbuf o = { 0 };
    if (!x->err[0]) {
        sbuf pre = { 0 };
        for (int k = 0; k < x->nts; k++)
            sb_printf(&pre, "uniform highp vec2 _sn_ts_%s; ", x->ts[k]);
        if (c.need_round)
            sb_puts(&pre, "highp float _sn_round(highp float v) { return floor(v + 0.5); } "
                          "highp vec2 _sn_round(highp vec2 v) { return floor(v + 0.5); } "
                          "highp vec3 _sn_round(highp vec3 v) { return floor(v + 0.5); } "
                          "highp vec4 _sn_round(highp vec4 v) { return floor(v + 0.5); } ");
        if (c.need_trunc)
            sb_puts(&pre, "highp float _sn_trunc(highp float v) { return sign(v) * floor(abs(v)); } "
                          "highp vec2 _sn_trunc(highp vec2 v) { return sign(v) * floor(abs(v)); } ");
        if (c.need_kill && c.main_brace >= 0)
            sb_puts(&pre, "mediump float _sn_kill; ");
        if (pre.buf && fragment && !fs_highp) {
            for (char *p = strstr(pre.buf, "highp"); p; p = strstr(p, "highp"))
                memcpy(p, "lowp ", 5);
        }
        if (pre.buf && c.first_fn >= 0)
            add_ins(&c.ins_before[c.first_fn], pre.buf);
        free(pre.buf);
        if (c.inits.buf && c.main_brace >= 0)
            add_ins(&c.ins_after[c.main_brace], c.inits.buf);
        int conv_out = fragment && c.outname[0] && strcmp(c.outtype, "vec4");
        if (fragment && c.main_brace >= 0 && (conv_out || c.need_kill)) {
            const char *conv = !conv_out                     ? ""
                             : !strcmp(c.outtype, "float") ? " gl_FragColor = vec4(_sn_out);"
                             : !strcmp(c.outtype, "vec2")  ? " gl_FragColor = vec4(_sn_out, 0.0, 1.0);"
                                                           : " gl_FragColor = vec4(_sn_out, 1.0);";
            char w[256];
            snprintf(w, sizeof(w), " void main(void) {%s _sn_main();%s%s }", c.need_kill ? " _sn_kill = 0.0;" : "",
                     c.need_kill ? " if (_sn_kill > 0.5) discard;" : "", conv);
            set_repl(&c, c.main_name, "_sn_main");
            add_ins(&c.ins_after[c.main_close], w);
        }

        if (x->es3)
            sb_puts(&o, "#version 100\n");
        if (c.need_deriv && fragment)
            sb_puts(&o, "#extension GL_OES_standard_derivatives : enable\n");
        for (int i = 0; i < c.n; i++) {
            if (c.ins_before[i])
                sb_puts(&o, c.ins_before[i]);
            if (c.repl[i])
                sb_puts(&o, c.repl[i]);
            else
                sb_put(&o, c.t[i].s, c.t[i].len);
            if (c.ins_after[i])
                sb_puts(&o, c.ins_after[i]);
        }
    }
    for (int i = 0; i <= c.n; i++) {
        free(c.repl[i]);
        free(c.ins_before[i]);
        free(c.ins_after[i]);
    }
    free(c.repl);
    free(c.ins_before);
    free(c.ins_after);
    free(c.inits.buf);
    free(c.t);
    x->src = o.buf ? o.buf : strdup("");
    return x->err[0] ? -1 : 0;
}

void sn_xlate_free(sn_xlate *x)
{
    free(x->src);
    x->src = NULL;
}

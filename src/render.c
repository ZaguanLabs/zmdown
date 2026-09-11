#define _XOPEN_SOURCE 700
#include "render.h"
#include "md4c.h"
#include "entity.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* A document tree decouples CommonMark parsing from width-dependent layout.
 * All state is per invocation. Callbacks copy their borrowed strings. */
enum { BLOCK, SPAN, TEXT };
enum { BOLD=1, ITALIC=2, CODE=4, STRIKE=8, HEADING=16, DIM=32, LINK=64 };
struct node {
    int category, type;
    unsigned value;
    int tight, task, align, autolink;
    char *text, *extra;
    size_t length, extra_length;
    struct node *child, *last, *next, *parent, *allocated_next;
};
struct buffer { char *data; size_t length, capacity; };
struct context {
    struct zmd_options options;
    struct node *root, *current, *allocated;
    size_t nodes, copied_bytes;
    unsigned depth;
    const char *error;
    struct buffer output;
};
struct glyph { char bytes[4]; unsigned char length, width, style, kind; };
enum { NORMAL, SPACE, BREAK, TAB };
struct glyphs { struct glyph *items; size_t count, capacity; };
struct prefix { char first[1024], rest[1024]; int pending; };
struct row { size_t start, end; unsigned width; };
struct rows { struct row *items; size_t count, capacity; };

static int fail(struct context *c, const char *error) {
    if (!c->error) c->error = error;
    return 1;
}
static int reserve(struct context *c, void **p, size_t *capacity,
                   size_t need, size_t element, size_t limit) {
    size_t next;
    void *result;
    if (c->error) return 1;
    if (need > limit) return fail(c, "document exceeds renderer resource limits");
    if (*capacity >= need) return 0;
    next = *capacity ? *capacity : 64;
    while (next < need) next = next > limit / 2 ? limit : next * 2;
    result = realloc(*p, next * element);
    if (!result) return fail(c, "out of memory");
    *p = result; *capacity = next;
    return 0;
}
static void output(struct context *c, const char *text, size_t length) {
    if (reserve(c, (void **)&c->output.data, &c->output.capacity,
                c->output.length + length + 1, 1, ZMDOWN_OUTPUT_LIMIT)) return;
    memcpy(c->output.data + c->output.length, text, length);
    c->output.length += length;
    c->output.data[c->output.length] = 0;
}
static void puts_out(struct context *c, const char *s) { output(c, s, strlen(s)); }
static char *copy_text(struct context *c, const char *s, size_t length) {
    char *p;
    if (length + 1 > ZMDOWN_OUTPUT_LIMIT - c->copied_bytes) {
        fail(c,"expanded Markdown exceeds 32 MiB"); return NULL;
    }
    c->copied_bytes += length + 1;
    p = malloc(length + 1);
    if (!p) { fail(c, "out of memory"); return NULL; }
    if (length) memcpy(p, s, length);
    p[length] = 0;
    return p;
}
static struct node *new_node(struct context *c, int category, int type) {
    struct node *n;
    if (++c->nodes > 100000) { fail(c, "too many Markdown nodes"); return NULL; }
    n = calloc(1, sizeof(*n));
    if (!n) { fail(c, "out of memory"); return NULL; }
    n->category = category; n->type = type; n->parent = c->current;
    n->allocated_next = c->allocated; c->allocated = n;
    if (c->current) {
        if (c->current->last) c->current->last->next = n;
        else c->current->child = n;
        c->current->last = n;
    } else c->root = n;
    return n;
}
static int enter_block(MD_BLOCKTYPE type, void *detail, void *userdata) {
    struct context *c = userdata;
    struct node *n;
    if (++c->depth > 128) return fail(c, "Markdown nesting exceeds 128 levels");
    n = new_node(c, BLOCK, type);
    if (!n) return 1;
    c->current = n;
    switch (type) {
    case MD_BLOCK_H: n->value = ((MD_BLOCK_H_DETAIL *)detail)->level; break;
    case MD_BLOCK_UL: n->tight = ((MD_BLOCK_UL_DETAIL *)detail)->is_tight; break;
    case MD_BLOCK_OL:
        n->tight = ((MD_BLOCK_OL_DETAIL *)detail)->is_tight;
        n->value = ((MD_BLOCK_OL_DETAIL *)detail)->start; break;
    case MD_BLOCK_LI:
        if (((MD_BLOCK_LI_DETAIL *)detail)->is_task)
            n->task = ((MD_BLOCK_LI_DETAIL *)detail)->task_mark == ' ' ? 1 : 2;
        break;
    case MD_BLOCK_CODE: {
        MD_ATTRIBUTE *a = &((MD_BLOCK_CODE_DETAIL *)detail)->lang;
        n->extra = copy_text(c, a->text, a->size); n->extra_length = a->size; break;
    }
    case MD_BLOCK_TABLE: n->value = ((MD_BLOCK_TABLE_DETAIL *)detail)->col_count; break;
    case MD_BLOCK_TH: case MD_BLOCK_TD:
        n->align = ((MD_BLOCK_TD_DETAIL *)detail)->align; break;
    default: break;
    }
    return c->error != NULL;
}
static int leave_block(MD_BLOCKTYPE type, void *detail, void *userdata) {
    struct context *c = userdata;
    (void)detail;
    if (!c->current || c->current->category!=BLOCK || c->current->type!=(int)type)
        return fail(c,"unbalanced Markdown parser callbacks");
    c->current = c->current->parent; --c->depth;
    return 0;
}
static int enter_span(MD_SPANTYPE type, void *detail, void *userdata) {
    struct context *c = userdata;
    struct node *n;
    MD_ATTRIBUTE *a = NULL;
    if (++c->depth > 128) return fail(c, "Markdown nesting exceeds 128 levels");
    n = new_node(c, SPAN, type);
    if (!n) return 1;
    c->current = n;
    if (type == MD_SPAN_A) {
        a = &((MD_SPAN_A_DETAIL *)detail)->href;
        n->autolink = ((MD_SPAN_A_DETAIL *)detail)->is_autolink;
    } else if (type == MD_SPAN_IMG) a = &((MD_SPAN_IMG_DETAIL *)detail)->src;
    if (a) { n->extra = copy_text(c, a->text, a->size); n->extra_length = a->size; }
    return c->error != NULL;
}
static int leave_span(MD_SPANTYPE type, void *detail, void *userdata) {
    struct context *c = userdata;
    (void)detail;
    if (!c->current || c->current->category!=SPAN || c->current->type!=(int)type)
        return fail(c,"unbalanced Markdown parser callbacks");
    c->current=c->current->parent; --c->depth;
    return 0;
}
static int text_callback(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *userdata) {
    struct context *c = userdata;
    struct node *n = new_node(c, TEXT, type);
    if (!n) return 1;
    n->text = copy_text(c, text, size); n->length = size;
    return c->error != NULL;
}

/* Decode UTF-8 ourselves so invalid input never reaches a terminal verbatim.
 * Cell width follows the process locale's wcwidth, without changing locale. */
static unsigned decode(const unsigned char *s, size_t length, size_t *used) {
    unsigned cp, minimum;
    size_t n, i;
    *used = 1;
    if (s[0] < 0x80) return s[0];
    if (s[0] >= 0xc2 && s[0] <= 0xdf) { n=2; cp=s[0]&31; minimum=0x80; }
    else if (s[0] >= 0xe0 && s[0] <= 0xef) { n=3; cp=s[0]&15; minimum=0x800; }
    else if (s[0] >= 0xf0 && s[0] <= 0xf4) { n=4; cp=s[0]&7; minimum=0x10000; }
    else return 0xfffd;
    if (n > length) return 0xfffd;
    for (i=1; i<n; ++i) {
        if ((s[i]&0xc0) != 0x80) return 0xfffd;
        cp = (cp<<6) | (s[i]&63);
    }
    if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return 0xfffd;
    *used = n;
    return cp;
}
static void push_cp(struct context *c, struct glyphs *v, unsigned cp, unsigned style, int literal) {
    struct glyph g = {{0},0,0,0,NORMAL};
    int width;
    if (c->error) return;
    if (cp == '\n') { g.bytes[0]='\n'; g.length=1; g.kind=BREAK; }
    else if (cp == '\t' && literal) { g.bytes[0]='\t'; g.length=1; g.kind=TAB; }
    else if (cp == ' ' || (cp == '\t' && !literal)) {
        if (!literal && v->count && v->items[v->count-1].kind == SPACE) return;
        g.bytes[0]=' '; g.length=1; g.width=1; g.kind=literal ? NORMAL : SPACE;
    } else if (cp < 32 || cp == 127 || (cp >= 0x80 && cp <= 0x9f)) {
        char escaped[16]; size_t i;
        snprintf(escaped, sizeof(escaped), "\\u%04X", cp);
        for (i=0; escaped[i]; ++i) push_cp(c,v,(unsigned char)escaped[i],style,1);
        return;
    } else {
        if (cp < 0x80) { g.bytes[0]=(char)cp; g.length=1; }
        else if (cp < 0x800) {
            g.bytes[0]=(char)(0xc0|(cp>>6)); g.bytes[1]=(char)(0x80|(cp&63)); g.length=2;
        } else if (cp < 0x10000) {
            g.bytes[0]=(char)(0xe0|(cp>>12)); g.bytes[1]=(char)(0x80|((cp>>6)&63));
            g.bytes[2]=(char)(0x80|(cp&63)); g.length=3;
        } else {
            g.bytes[0]=(char)(0xf0|(cp>>18)); g.bytes[1]=(char)(0x80|((cp>>12)&63));
            g.bytes[2]=(char)(0x80|((cp>>6)&63)); g.bytes[3]=(char)(0x80|(cp&63)); g.length=4;
        }
        width = wcwidth((wchar_t)cp);
        g.width = width < 0 ? 1 : (unsigned char)width;
    }
    g.style=(unsigned char)style;
    if (reserve(c,(void **)&v->items,&v->capacity,v->count+1,sizeof(g),2u*1024u*1024u)) return;
    v->items[v->count++]=g;
}
static void add_text(struct context *c, struct glyphs *v, const char *s, size_t length,
                     unsigned style, int literal) {
    size_t i=0, used;
    while (i<length && !c->error) {
        unsigned cp=decode((const unsigned char *)s+i,length-i,&used);
        push_cp(c,v,cp,style,literal); i+=used;
    }
}
static void add_string(struct context *c, struct glyphs *v, const char *s, unsigned style) {
    add_text(c,v,s,strlen(s),style,0);
}
static int add_entity(struct context *c, struct glyphs *v, const char *s, size_t n, unsigned style) {
    const ENTITY *entity;
    if (n>=4 && s[0]=='&' && s[1]=='#' && s[n-1]==';') {
        unsigned cp=0, base=10; size_t i=2;
        if (s[i]=='x' || s[i]=='X') { base=16; ++i; }
        for (;i<n-1;++i) {
            unsigned digit;
            if (s[i]>='0' && s[i]<='9') digit=(unsigned)(s[i]-'0');
            else if (base==16 && s[i]>='a' && s[i]<='f') digit=(unsigned)(s[i]-'a'+10);
            else if (base==16 && s[i]>='A' && s[i]<='F') digit=(unsigned)(s[i]-'A'+10);
            else return 0;
            if (cp<=0x10ffff) cp=cp*base+digit;
        }
        if (!cp || cp>0x10ffff || (cp>=0xd800 && cp<=0xdfff)) cp=0xfffd;
        push_cp(c,v,cp,style,1); return 1;
    }
    entity=entity_lookup(s,n);
    if (!entity) return 0;
    push_cp(c,v,entity->codepoints[0],style,1);
    if (entity->codepoints[1]) push_cp(c,v,entity->codepoints[1],style,1);
    return 1;
}
static void add_attribute(struct context *c, struct glyphs *v, const char *s, size_t n, unsigned style) {
    size_t i=0, j, used;
    while (i<n && !c->error) {
        if (s[i]=='&') {
            for (j=i+1;j<n && j-i<64 && s[j]!=';';++j) {}
            if (j<n && s[j]==';' && add_entity(c,v,s+i,j-i+1,style)) { i=j+1; continue; }
        }
        push_cp(c,v,decode((const unsigned char *)s+i,n-i,&used),style,1); i+=used;
    }
}
static void inline_nodes(struct context *c, struct node *n, struct glyphs *v, unsigned style, int literal) {
    for (;n && !c->error;n=n->next) {
        unsigned next_style=style;
        if (n->category==BLOCK) break;
        if (n->category==TEXT) {
            if (n->type==MD_TEXT_SOFTBR) push_cp(c,v,' ',style,0);
            else if (n->type==MD_TEXT_BR) push_cp(c,v,'\n',style,1);
            else if (n->type==MD_TEXT_NULLCHAR) push_cp(c,v,0xfffd,style,1);
            else if (n->type==MD_TEXT_ENTITY) {
                if (!add_entity(c,v,n->text,n->length,style)) add_text(c,v,n->text,n->length,style,literal);
            } else add_text(c,v,n->text,n->length,style,literal || n->type==MD_TEXT_CODE || n->type==MD_TEXT_HTML);
            continue;
        }
        if (n->category==SPAN) {
            switch (n->type) {
            case MD_SPAN_EM: next_style|=ITALIC; break;
            case MD_SPAN_STRONG: next_style|=BOLD; break;
            case MD_SPAN_CODE: next_style|=CODE; break;
            case MD_SPAN_DEL: next_style|=STRIKE; break;
            case MD_SPAN_A: next_style|=LINK; break;
            case MD_SPAN_IMG: add_string(c,v,"[Image: ",DIM); break;
            default: break;
            }
        }
        inline_nodes(c,n->child,v,next_style,literal);
        if (n->category==SPAN && n->type==MD_SPAN_IMG) add_string(c,v,"]",DIM);
        if (n->category==SPAN && (n->type==MD_SPAN_A || n->type==MD_SPAN_IMG) &&
            n->extra_length && c->options.links && !n->autolink) {
            add_string(c,v," (",DIM);
            add_attribute(c,v,n->extra,n->extra_length,DIM);
            add_string(c,v,")",DIM);
        }
    }
}
static void style_out(struct context *c, unsigned style) {
    if (!c->options.color) return;
    puts_out(c,"\033[0");
    if (style&BOLD) puts_out(c,";1");
    if (style&ITALIC) puts_out(c,";3");
    if (style&DIM) puts_out(c,";2");
    if (style&STRIKE) puts_out(c,";9");
    if (style&LINK) puts_out(c,";4");
    if (style&HEADING) puts_out(c,";36");
    else if (style&CODE) puts_out(c,";33");
    puts_out(c,"m");
}
static void emit_range(struct context *c, const struct glyphs *v, size_t start, size_t end) {
    unsigned style=0; size_t i;
    for (i=start;i<end && !c->error;++i) {
        if (style!=v->items[i].style) { style=v->items[i].style; style_out(c,style); }
        output(c,v->items[i].bytes,v->items[i].length);
    }
    if (style) style_out(c,0);
}
static void blank(struct context *c) {
    if (c->output.length && (c->output.length<2 || c->output.data[c->output.length-2]!='\n')) puts_out(c,"\n");
}
static unsigned prefix_width(struct context *c, const struct prefix *p) {
    size_t a=strlen(p->first), b=strlen(p->rest);
    unsigned width=(unsigned)(a>b?a:b);
    /* Prefixes are generated ASCII. Drop them if they leave no content cell. */
    return width<c->options.width ? width : 0;
}
static void emit_prefix(struct context *c, struct prefix *p) {
    if (prefix_width(c,p)) puts_out(c,p->pending?p->first:p->rest);
    p->pending=0;
}
static int extend_prefix(struct context *c, struct prefix *p, const char *first, const char *rest) {
    char base[1024]; size_t a=strlen(p->rest), b;
    strcpy(base,p->pending?p->first:p->rest); b=strlen(base);
    if (b+strlen(first)>=sizeof(p->first) || a+strlen(rest)>=sizeof(p->rest))
        return fail(c,"Markdown indentation is too deep");
    strcpy(p->first,base); strcat(p->first,first); strcat(p->rest,rest); p->pending=1;
    return 0;
}
static void expand_tabs(struct context *c, struct glyphs *v) {
    struct glyphs result={0}; unsigned column=0; size_t i;
    for (i=0;i<v->count && v->items[i].kind!=TAB;++i) {}
    if (i==v->count) return;
    for (i=0;i<v->count && !c->error;++i) {
        struct glyph g=v->items[i];
        if (g.kind==TAB) {
            unsigned n=4-column%4;
            while (n--) { push_cp(c,&result,' ',g.style,1); ++column; }
        } else {
            if (reserve(c,(void **)&result.items,&result.capacity,result.count+1,sizeof(g),2u*1024u*1024u)) break;
            result.items[result.count++]=g;
            if (g.kind==BREAK) column=0; else column+=g.width;
        }
    }
    free(v->items); *v=result;
}
static struct row next_row(struct context *c, const struct glyphs *v, size_t *position,
                            unsigned width, int literal) {
    struct row r={*position,*position,0};
    size_t i=*position, space=(size_t)-1;
    unsigned at_space=0;
    if (!literal) while (i<v->count && v->items[i].kind==SPACE) ++i;
    r.start=i;
    while (i<v->count && v->items[i].kind!=BREAK) {
        unsigned w=v->items[i].width;
        if (r.width+w>width) {
            if (!literal && v->items[i].kind==SPACE) break;
            if (i==r.start) { fail(c,"width is too small for a complete character"); ++i; }
            else if (!literal && space!=(size_t)-1) { i=space; r.width=at_space; }
            break;
        }
        if (!literal && v->items[i].kind==SPACE) { space=i; at_space=r.width; }
        r.width+=w; ++i;
    }
    r.end=i;
    if (!literal) while (r.end>r.start && v->items[r.end-1].kind==SPACE) { --r.end; --r.width; }
    if (i<v->count && v->items[i].kind==BREAK) ++i;
    else if (!literal) while (i<v->count && v->items[i].kind==SPACE) ++i;
    *position=i;
    return r;
}
static void emit_wrapped(struct context *c, struct glyphs *v, struct prefix *p, int literal) {
    size_t position=0;
    unsigned width=c->options.width-prefix_width(c,p);
    expand_tabs(c,v);
    while (position<v->count && !c->error) {
        struct row r=next_row(c,v,&position,width,literal);
        if (c->error) break;
        emit_prefix(c,p); emit_range(c,v,r.start,r.end); puts_out(c,"\n");
    }
}
static void render_children(struct context *, struct node *, struct prefix *, int);
static void render_table(struct context *, struct node *, struct prefix *);
static void render_block(struct context *c, struct node *n, struct prefix *p) {
    struct glyphs text={0};
    switch (n->type) {
    case MD_BLOCK_DOC: render_children(c,n->child,p,0); break;
    case MD_BLOCK_QUOTE: {
        struct prefix q=*p;
        if (!extend_prefix(c,&q,"> ","> ")) render_children(c,n->child,&q,0);
        p->pending=0; break;
    }
    case MD_BLOCK_UL: case MD_BLOCK_OL: {
        struct node *item; unsigned long number=n->value; int first=1;
        for (item=n->child;item && !c->error;item=item->next) {
            struct prefix q=*p; char marker[48], indent[48];
            if (!first && !n->tight) blank(c);
            if (item->task) snprintf(marker,sizeof(marker),"- [%c] ",item->task==2?'x':' ');
            else if (n->type==MD_BLOCK_OL) snprintf(marker,sizeof(marker),"%lu. ",number++);
            else strcpy(marker,"- ");
            memset(indent,' ',strlen(marker)); indent[strlen(marker)]=0;
            if (extend_prefix(c,&q,marker,indent)) break;
            if (item->child) render_children(c,item->child,&q,n->tight);
            else { emit_prefix(c,&q); puts_out(c,"\n"); }
            p->pending=0; first=0;
        }
        break;
    }
    case MD_BLOCK_H:
        inline_nodes(c,n->child,&text,BOLD|HEADING,0);
        emit_wrapped(c,&text,p,0); break;
    case MD_BLOCK_HR: {
        unsigned width=c->options.width-prefix_width(c,p), i;
        emit_prefix(c,p);
        for (i=0;i<width;++i) puts_out(c,"-");
        puts_out(c,"\n"); break;
    }
    case MD_BLOCK_CODE: {
        struct prefix q=*p;
        if (n->extra_length) {
            add_attribute(c,&text,n->extra,n->extra_length,DIM);
            emit_wrapped(c,&text,&q,0); free(text.items); memset(&text,0,sizeof(text));
        }
        if (!extend_prefix(c,&q,"  ","  ")) {
            inline_nodes(c,n->child,&text,CODE,1); emit_wrapped(c,&text,&q,1);
        }
        p->pending=0; break;
    }
    case MD_BLOCK_HTML:
        inline_nodes(c,n->child,&text,DIM,1); emit_wrapped(c,&text,p,1); break;
    case MD_BLOCK_TABLE: render_table(c,n,p); break;
    default:
        inline_nodes(c,n->child,&text,0,0); emit_wrapped(c,&text,p,0); break;
    }
    free(text.items);
}
static void render_children(struct context *c, struct node *n, struct prefix *p, int compact) {
    int first=1;
    while (n && !c->error) {
        if (!first && !compact) blank(c);
        if (n->category==BLOCK) {
            render_block(c,n,p); n=n->next;
        } else {
            /* MD4C omits paragraph callbacks inside tight list items. */
            struct glyphs text={0};
            inline_nodes(c,n,&text,0,0); emit_wrapped(c,&text,p,0); free(text.items);
            do { n=n->next; } while (n && n->category!=BLOCK);
        }
        first=0;
    }
}

struct cell { struct glyphs text; struct rows rows; int align; };
static void spaces(struct context *c, unsigned n) { while (n-- && !c->error) puts_out(c," "); }
static void table_border(struct context *c, struct prefix *p, unsigned *widths, unsigned columns) {
    unsigned col, i;
    emit_prefix(c,p); puts_out(c,"+");
    for (col=0;col<columns;++col) {
        for (i=0;i<widths[col]+2;++i) puts_out(c,"-");
        puts_out(c,"+");
    }
    puts_out(c,"\n");
}
static void render_table(struct context *c, struct node *n, struct prefix *p) {
    struct node *section, *tr, *td;
    struct cell *cells=NULL;
    unsigned *widths=NULL, *minimum=NULL, columns=n->value, rows=0, r=0, col;
    unsigned budget=c->options.width-prefix_width(c,p), total=0;
    size_t count, i;
    if (!columns || columns>256) { fail(c,"table exceeds 256 columns"); return; }
    for (section=n->child;section;section=section->next)
        for (tr=section->child;tr;tr=tr->next) ++rows;
    count=(size_t)rows*columns;
    if (count>50000) { fail(c,"table exceeds 50000 cells"); return; }
    cells=calloc(count?count:1,sizeof(*cells));
    widths=calloc(columns,sizeof(*widths)); minimum=calloc(columns,sizeof(*minimum));
    if (!cells || !widths || !minimum) { fail(c,"out of memory"); goto done; }
    for (col=0;col<columns;++col) widths[col]=minimum[col]=3;
    for (section=n->child;section;section=section->next) {
        for (tr=section->child;tr;tr=tr->next,++r) {
            for (td=tr->child,col=0;td && col<columns;td=td->next,++col) {
                struct cell *cell=&cells[(size_t)r*columns+col]; unsigned line=0;
                cell->align=td->align;
                inline_nodes(c,td->child,&cell->text,r==0?BOLD:0,0);
                expand_tabs(c,&cell->text);
                for (i=0;i<cell->text.count;++i) {
                    struct glyph *g=&cell->text.items[i];
                    if (g->width>minimum[col]) minimum[col]=g->width;
                    if (g->kind==BREAK) line=0; else line+=g->width;
                    if (line>widths[col]) widths[col]=line;
                }
            }
        }
    }
    total=3*columns+1;
    for (col=0;col<columns;++col) total+=minimum[col];
    if (total>budget) {
        /* When a grid cannot fit, stack cells with their header labels. */
        for (r=1;r<rows && !c->error;++r) {
            if (r>1) blank(c);
            for (col=0;col<columns;++col) {
                struct glyphs line={0};
                struct glyphs *header=&cells[col].text, *body=&cells[(size_t)r*columns+col].text;
                for (i=0;i<header->count;++i) {
                    struct glyph g=header->items[i];
                    if (reserve(c,(void **)&line.items,&line.capacity,line.count+1,sizeof(g),2u*1024u*1024u)) break;
                    line.items[line.count++]=g;
                }
                add_string(c,&line,": ",0);
                for (i=0;i<body->count;++i) {
                    struct glyph g=body->items[i];
                    if (reserve(c,(void **)&line.items,&line.capacity,line.count+1,sizeof(g),2u*1024u*1024u)) break;
                    line.items[line.count++]=g;
                }
                emit_wrapped(c,&line,p,0); free(line.items);
            }
        }
        if (rows==1) for (col=0;col<columns;++col) emit_wrapped(c,&cells[col].text,p,0);
        goto done;
    }
    total=3*columns+1;
    for (col=0;col<columns;++col) {
        if (widths[col]>budget) widths[col]=budget;
        total+=widths[col];
    }
    while (total>budget) {
        unsigned widest=0;
        for (col=1;col<columns;++col)
            if (widths[col]-minimum[col]>widths[widest]-minimum[widest]) widest=col;
        --widths[widest]; --total;
    }
    for (r=0;r<rows && !c->error;++r) for (col=0;col<columns;++col) {
        struct cell *cell=&cells[(size_t)r*columns+col]; size_t position=0;
        while (position<cell->text.count && !c->error) {
            struct row row=next_row(c,&cell->text,&position,widths[col],0);
            if (reserve(c,(void **)&cell->rows.items,&cell->rows.capacity,cell->rows.count+1,sizeof(row),100000)) break;
            cell->rows.items[cell->rows.count++]=row;
        }
    }
    table_border(c,p,widths,columns);
    for (r=0;r<rows && !c->error;++r) {
        size_t height=1, y;
        for (col=0;col<columns;++col)
            if (cells[(size_t)r*columns+col].rows.count>height) height=cells[(size_t)r*columns+col].rows.count;
        for (y=0;y<height;++y) {
            emit_prefix(c,p); puts_out(c,"|");
            for (col=0;col<columns;++col) {
                struct cell *cell=&cells[(size_t)r*columns+col];
                struct row row={0,0,0}; unsigned padding,left=0;
                if (y<cell->rows.count) row=cell->rows.items[y];
                padding=widths[col]-row.width;
                if (cell->align==MD_ALIGN_RIGHT) left=padding;
                else if (cell->align==MD_ALIGN_CENTER) left=padding/2;
                spaces(c,1+left); emit_range(c,&cell->text,row.start,row.end);
                spaces(c,1+padding-left); puts_out(c,"|");
            }
            puts_out(c,"\n");
        }
        if (r==0 || r+1==rows) table_border(c,p,widths,columns);
    }
done:
    if (cells) for (i=0;i<count;++i) { free(cells[i].text.items); free(cells[i].rows.items); }
    free(cells); free(widths); free(minimum);
}

int zmd_render(const char *input, size_t length, const struct zmd_options *options,
               char **result, size_t *result_length, const char **error) {
    struct context c={0}; struct prefix prefix={{0},{0},1};
    MD_PARSER parser={0}; struct node *n; int status;
    *result=NULL; *result_length=0; *error=NULL;
    if (length>ZMDOWN_INPUT_LIMIT) { *error="input exceeds 4 MiB"; return 1; }
    if (!options || !options->width || options->width>4096) { *error="width must be between 1 and 4096"; return 1; }
    c.options=*options;
    parser.flags=options->gfm ? MD_DIALECT_GITHUB : MD_DIALECT_COMMONMARK;
    parser.enter_block=enter_block; parser.leave_block=leave_block;
    parser.enter_span=enter_span; parser.leave_span=leave_span; parser.text=text_callback;
    status=md_parse(input,(MD_SIZE)length,&parser,&c);
    if (status && !c.error) fail(&c,"Markdown parser failed");
    if (!c.error && c.root) render_block(&c,c.root,&prefix);
    /* Ensure even an empty successful result is an owned, terminated string. */
    if (!c.error) output(&c,"",0);
    while ((n=c.allocated)) {
        c.allocated=n->allocated_next;
        free(n->text); free(n->extra); free(n);
    }
    if (c.error) { free(c.output.data); *error=c.error; return 1; }
    *result=c.output.data; *result_length=c.output.length;
    return 0;
}

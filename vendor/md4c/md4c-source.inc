/* zmdown's optional source-position extension to MD4C (MIT).
 * The grouping pass records physical lines, prefix cuts and container spans.
 * The callback pass looks them up after MD4C has resolved references, tight
 * paragraphs and table cells. All records belong to one parse. */

typedef struct {
    OFF beg, code_beg;
    unsigned first_cut, n_cuts;
    int closing_fence;
} MD_SOURCE_LINE;

typedef struct { unsigned first, stop; } MD_SOURCE_CONTAINER;

typedef struct MD_SOURCE_tag {
    MD_SOURCE_CALLBACK emit;
    MD_SOURCE_LINE* lines;
    OFF* cuts;
    MD_SOURCE_CONTAINER* containers;
    unsigned n_lines, alloc_lines, n_cuts, alloc_cuts;
    unsigned n_containers, alloc_containers, next_container;
    unsigned line_index, stack[128], depth, fence_indent;
} MD_SOURCE;

static void*
md_source_grow(void* ptr, unsigned* capacity, unsigned limit, size_t element)
{
    unsigned n = (*capacity ? *capacity * 2 : 64);
    void* next;
    if(*capacity >= limit)
        return NULL;
    if(n > limit)
        n = limit;
    next = realloc(ptr, n * element);
    if(next != NULL)
        *capacity = n;
    return next;
}

static int
md_source_begin_line(MD_SOURCE* s, OFF beg)
{
    MD_SOURCE_LINE* line;
    if(s->n_lines == s->alloc_lines) {
        MD_SOURCE_LINE* next = md_source_grow(s->lines, &s->alloc_lines, 1048576, sizeof(*next));
        if(next == NULL)
            return MD_SOURCE_RESOURCE_ERROR;
        s->lines = next;
    }
    s->line_index = s->n_lines++;
    line = &s->lines[s->line_index];
    *line = (MD_SOURCE_LINE){ .beg = beg, .code_beg = beg, .first_cut = s->n_cuts };
    return 0;
}

/* Consume only whole bytes within the structural column budget. Retain a
 * tab if it contributes even one column to the selected content. */
static OFF
md_source_indent(MD_CTX* ctx, OFF off, unsigned* column, unsigned target, OFF limit)
{
    while(off < limit && *column < target && ISBLANK(off)) {
        unsigned next = (CH(off) == _T('\t') ? (*column + 4) & ~3u : *column + 1);
        if(next > target)
            break;
        *column = next;
        off++;
    }
    return off;
}

static int
md_source_cut(MD_SOURCE* s, unsigned depth, OFF off)
{
    MD_SOURCE_LINE* line = &s->lines[s->line_index];
    if(depth > SIZEOF_ARRAY(s->stack))
        return MD_SOURCE_RESOURCE_ERROR;
    if(depth == 0 || depth > line->n_cuts + 1)
        return -1;
    s->n_cuts = line->first_cut + depth - 1;
    if(s->n_cuts == s->alloc_cuts) {
        OFF* next = md_source_grow(s->cuts, &s->alloc_cuts, 4194304, sizeof(*next));
        if(next == NULL)
            return MD_SOURCE_RESOURCE_ERROR;
        s->cuts = next;
    }
    s->cuts[s->n_cuts++] = off;
    line->n_cuts = depth;
    return 0;
}

static int
md_source_container_boundary(MD_SOURCE* s, int opening)
{
    if(opening) {
        if(s->depth == SIZEOF_ARRAY(s->stack))
            return MD_SOURCE_RESOURCE_ERROR;
        if(s->n_containers == s->alloc_containers) {
            MD_SOURCE_CONTAINER* next = md_source_grow(s->containers, &s->alloc_containers,
                                                        100000, sizeof(*next));
            if(next == NULL)
                return MD_SOURCE_RESOURCE_ERROR;
            s->containers = next;
        }
        s->stack[s->depth++] = s->n_containers;
        s->containers[s->n_containers++].first = s->line_index;
    } else {
        if(s->depth == 0)
            return -1;
        s->containers[s->stack[--s->depth]].stop = s->line_index;
    }
    return 0;
}

static unsigned
md_source_line_at(const MD_SOURCE* s, OFF anchor)
{
    unsigned lo = 0, hi = s->n_lines;
    while(lo + 1 < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if(s->lines[mid].beg <= anchor)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}

static OFF
md_source_start(const MD_SOURCE* s, unsigned i, int depth)
{
    const MD_SOURCE_LINE* line = &s->lines[i];
    unsigned cuts;
    if(depth < 0)
        return line->code_beg;
    cuts = MIN((unsigned)depth, line->n_cuts);
    return cuts ? s->cuts[line->first_cut + cuts - 1] : line->beg;
}

/* Each block emits its ordered nonempty slices followed by its extent/count.
 * The extent starts after enclosing prefixes on the first physical line. */
static int
md_source_lines(MD_CTX* ctx, unsigned first, unsigned stop, int outer, int inner,
                unsigned skip_first, unsigned skip_last)
{
    MD_SOURCE* s = ctx->source;
    unsigned i, count = 0;
    OFF beg = 0, end = 0, extent_end;
    int ret = 0;
    if(first >= stop || stop > s->n_lines || skip_first + skip_last > stop - first)
        return -1;
    for(i = first + skip_first; i < stop - skip_last; i++) {
        OFF from = md_source_start(s, i, inner);
        OFF to = (i + 1 < s->n_lines ? s->lines[i+1].beg : ctx->size);
        if(from == to)
            continue;
        if(end != from) {
            if(end > beg)
                MD_CHECK(s->emit(beg, end, ++count, false, ctx->userdata));
            beg = from;
        }
        end = to;
    }
    if(end > beg)
        MD_CHECK(s->emit(beg, end, ++count, false, ctx->userdata));
    extent_end = (stop < s->n_lines ? s->lines[stop].beg : ctx->size);
    MD_CHECK(s->emit(md_source_start(s, first, outer), extent_end, count, true, ctx->userdata));
abort:
    return ret;
}

static int
md_source_slice(MD_CTX* ctx, OFF beg, OFF end)
{
    int ret = 0;
    if(beg < end)
        MD_CHECK(ctx->source->emit(beg, end, 1, false, ctx->userdata));
    MD_CHECK(ctx->source->emit(beg, end, beg < end, true, ctx->userdata));
abort:
    return ret;
}

static int
md_source_container(MD_CTX* ctx, MD_BLOCKTYPE type)
{
    MD_SOURCE* s = ctx->source;
    int outer = ctx->n_containers - (type == MD_BLOCK_LI);
    int inner = outer + (type != MD_BLOCK_UL && type != MD_BLOCK_OL);
    MD_SOURCE_CONTAINER span;
    if(s->next_container >= s->n_containers)
        return -1;
    span = s->containers[s->next_container++];
    return md_source_lines(ctx, span.first, span.stop, outer, inner, 0, 0);
}

static int
md_source_rows(MD_CTX* ctx, OFF anchor, unsigned count)
{
    unsigned first = md_source_line_at(ctx->source, anchor);
    return md_source_lines(ctx, first, first + count, ctx->n_containers, ctx->n_containers, 0, 0);
}

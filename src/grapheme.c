#include "grapheme.h"
#include <stddef.h>
struct unicode_range { unsigned first, last, value; };
#include "grapheme_data.h"
static unsigned lookup(const struct unicode_range *ranges, size_t n, unsigned cp) {
    size_t lo=0, hi=n;
    while (lo<hi) {
        size_t mid=lo+(hi-lo)/2;
        if (cp<ranges[mid].first) hi=mid;
        else if (cp>ranges[mid].last) lo=mid+1;
        else return ranges[mid].value;
    }
    return 0;
}
#define PROPERTY(table, cp) lookup(table,sizeof(table)/sizeof(*table),cp)
int zmd_emoji_presentation(unsigned cp) { return (int)PROPERTY(presentation,cp); }
int zmd_extended_pictographic(unsigned cp) { return (int)PROPERTY(pictographic,cp); }
int zmd_grapheme_base(unsigned cp) {
    unsigned p=PROPERTY(gcb,cp);
    return p!=G_EXTEND && p!=G_ZWJ && p!=G_SPACINGMARK && p!=G_PREPEND;
}
static int control(unsigned p) { return p==G_CR || p==G_LF || p==G_CONTROL; }
int zmd_grapheme_break(struct zmd_grapheme_state *s, unsigned cp) {
    unsigned p=PROPERTY(gcb,cp), previous=s->previous, ic=PROPERTY(incb,cp);
    int ep=zmd_extended_pictographic(cp), boundary=1;
    if (!s->have_previous) boundary=1;
    else if (previous==G_CR && p==G_LF) boundary=0;
    else if (control(previous) || control(p)) boundary=1;
    else if (previous==G_L && (p==G_L || p==G_V || p==G_LV || p==G_LVT)) boundary=0;
    else if ((previous==G_LV || previous==G_V) && (p==G_V || p==G_T)) boundary=0;
    else if ((previous==G_LVT || previous==G_T) && p==G_T) boundary=0;
    else if (p==G_EXTEND || p==G_ZWJ || p==G_SPACINGMARK || previous==G_PREPEND) boundary=0;
    else if (ic==1 && s->indic==2) boundary=0;
    else if (ep && s->emoji==2) boundary=0;
    else if (previous==G_REGIONAL_INDICATOR && p==G_REGIONAL_INDICATOR && s->regional%2) boundary=0;
    if (ic==1) s->indic=1;
    else if (ic==2 && s->indic) s->indic=2;
    else if (ic!=3) s->indic=0;
    if (ep) s->emoji=1;
    else if (p==G_ZWJ && s->emoji==1) s->emoji=2;
    else if (!(p==G_EXTEND && s->emoji==1)) s->emoji=0;
    s->regional=p==G_REGIONAL_INDICATOR ? s->regional+1 : 0;
    s->previous=p; s->have_previous=1;
    return boundary;
}

// The languages (src/lang.c): every line there is with things put in it, cut short, joined up and mixed, in every language, twice over. Run by run.sh with the memory checker
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../src/lang.c"

void plat_log(const char * fmt, ...) { (void)fmt; }
const char * plat_language(void) { return "en"; }

static uint32_t r_ = 1;
static uint32_t rnd(uint32_t n) { r_ ^= r_ << 13, r_ ^= r_ >> 17, r_ ^= r_ << 5; return n ? r_ % n : 0; }

// what printf would make of one of the game's own formats, whatever it wants put in it
static void made(const char * f, char * o, size_t size, bool odd)
{
    static const char * const in[] = {"", "s", "On", "Guitar", "Easy", "Search and Destroy", "a%sb", "%", "Verse 2", "\xC3\xA3", "x - y", "   ", "The Song With A Very Long Name That Goes On", "{2}", "Off"};
    size_t k = 0;
    while (*f && k + 80 < size) {
        const char * e = put_end(f);
        if (!e) {
            f += *f == '%' && f[1] == '%';
            o[k++] = *f++;
            continue;
        }
        if (e[-1] == 's' || e[-1] == 'c')
            k += (size_t)snprintf(o + k, size - k, "%s", in[rnd(sizeof(in) / sizeof(in[0]))]);
        else if (odd && !rnd(4))
            k += (size_t)snprintf(o + k, size - k, "%s", in[rnd(5)]);
        else if (rnd(2))
            k += (size_t)snprintf(o + k, size - k, "%d", rnd(2) ? (int)rnd(4) : -(int)rnd(100000));
        else
            k += (size_t)snprintf(o + k, size - k, "%.1f", rnd(9000) / 7.0);
        f = e;
    }
    o[k] = 0;
}

int main(int argc, char ** argv)
{
    const long rounds = argc > 1 ? atol(argv[1]) : 40;
    long asked = 0, found = 0;
    unsigned sum = 0;
    static char names[64] = "Easy";
    lang_names(NAMES_PLAYERS, names, sizeof(names));
    for (int l = LANG_EN; l < LANG_COUNT; l++) {
        lang_set(langs[l].code);
        if (tr(names) != names || strcmp(tr(AS_IS "Easy"), "Easy")) {
            fprintf(stderr, "a name was put into %s\n", langs[l].code);
            return 1;
        }
        // every whole line is found, and says what the table does
        for (int i = 0; i < langs[l].n; i++)
            if (!has_put(langs[l].l[i].en) && strcmp(tr(langs[l].l[i].en), langs[l].l[i].to)) {
                fprintf(stderr, "%s: \"%s\" is \"%s\", not \"%s\"\n", langs[l].code, langs[l].l[i].en, tr(langs[l].l[i].en), langs[l].l[i].to);
                return 1;
            }
        const int n = langs[LANG_PT].n;
        for (long k = 0; k < rounds * n; k++) {
            char a[2048], b[1024];
            made(langs[LANG_PT].l[rnd((uint32_t)n)].en, a, sizeof(b), rnd(3) == 0);
            const uint32_t how = rnd(12);
            if (how == 0)
                a[rnd((uint32_t)strlen(a) + 1)] = 0;                // cut short
            else if (how == 1) {
                static const char * const joint[] = {" - ", "   ", ", ", " \xC2\xB7 ", "  -  ", " / "};
                made(langs[LANG_PT].l[rnd((uint32_t)n)].en, b, sizeof(b), false);
                if (strlen(a) + strlen(b) + 8 < sizeof(a))
                    strcat(a, joint[rnd(6)]), strcat(a, b);
            } else if (how == 2)
                for (char * c = a; *c; c++)
                    *c = (char)toupper((unsigned char)*c);
            else if (how == 3 && a[0])
                a[rnd((uint32_t)strlen(a))] = (char)(1 + rnd(255));
            else if (how == 4)
                snprintf(b, sizeof(b), "< %.900s >", a), snprintf(a, sizeof(a), "%s", b);
            else if (how == 5)
                snprintf(b, sizeof(b), "  %.900s   ", a), snprintf(a, sizeof(a), "%s", b);
            const char * t = tr(a);
            asked++, found += t != a;
            sum += (unsigned)strlen(t);
        }
    }
    lang_set("en");
    printf("lang: %ld lines asked for, %ld put into another language (%u)\n", asked, found, sum);
    return 0;
}

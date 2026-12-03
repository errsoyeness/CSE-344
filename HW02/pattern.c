#include "procSearch.h"

static int match_here(const char *pat, int pi, int plen,
                      const char *text, int ti, int tlen) {
    if (pi == plen) return 1; /* reached end of pattern — match succeeded */

    char pc = (char)tolower((unsigned char)pat[pi]); /* current pattern char, lowercased */

    if (pi + 1 < plen && pat[pi + 1] == '+') { /* next char is '+' → quantifier */
        if (ti >= tlen || (char)tolower((unsigned char)text[ti]) != pc)
            return 0; /* must match at least one pc — failed */
        ti++;         /* consume the mandatory first occurrence */

        while (1) { /* try rest of pattern from here; if fail, consume one more pc */
            if (match_here(pat, pi + 2, plen, text, ti, tlen))
                return 1; /* rest of pattern matched — success */
            if (ti >= tlen || (char)tolower((unsigned char)text[ti]) != pc)
                break;    /* no more pc to consume — give up */
            ti++;         /* consume one more pc and retry */
        }
        return 0; /* all options exhausted — fail */

    } else { /* literal character — must match exactly */
        if (ti >= tlen || (char)tolower((unsigned char)text[ti]) != pc)
            return 0; /* mismatch */
        return match_here(pat, pi + 1, plen, text, ti + 1, tlen); /* advance both */
    }
}

int pattern_match(const char *pattern, const char *text) {
    int tlen = (int)strlen(text);
    int plen = (int)strlen(pattern);
    for (int i = 0; i < tlen; i++)       /* try every starting position in text */
        if (match_here(pattern, 0, plen, text, i, tlen))
            return 1; /* pattern found starting at offset i */
    return 0; /* pattern not found anywhere */
}

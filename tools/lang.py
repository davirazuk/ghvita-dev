#!/usr/bin/env python3
"""The game in other languages: tools/lang/lines.txt -> src/lang_<code>.inc.

    lang.py             make the files the game is built with, checking every line on the way
    lang.py --missing   what a player can read in the sources that has no line yet

lines.txt has a line of the game's a line: the English exactly as it stands in the source, then Portuguese, Spanish,
French, German and Italian, a | between them (an empty one: the English is shown). In a translation:
    %s %d ...       what's put in, in the English one's order; put into the other language itself if it has a line
    %S              the same, but a name: never translated
    %T              the same, and it must have a line: else this isn't the English one meant ("Tap%s")
    {2}             the second thing put in, wherever it's wanted
    {2?songs:song}  one or the other, by whether the second is more than one (a number) or there at all (a text)
    {X} {O} {ST}    buttons, as in the English
"""
import glob
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
LINES = os.path.join(ROOT, 'tools', 'lang', 'lines.txt')
CODES = ['pt', 'es', 'fr', 'de', 'it']
PUT = re.compile(r'%(?:%|[-+0#]*[\d.*]*(?:ll|l|z|h)?([a-zA-Z]))')         # ("15% faster": that one's only a percent)
CALLS = set('''plat_log getenv fprintf printf strcmp strncmp fopen strstr sscanf asset_path atlas_get perror remove rename
opendir strcasecmp strncasecmp strchr strcspn strspn memcmp jget json_get json_str json_find made_word tex_load plat_thread
snd_load EM_ASM EM_JS EM_ASYNC_JS plat_gl_proc qb dl_mkdirs curl_easy_setopt curl_slist_append plat_wait_asset atoi fputs STEP
hash_n lang_of disc_moments small_open'''.split())
FILES = '''setup.inc main.c rogue.inc game.c songs.c dl.c career.c tour.c achieve.c update.c mp.c p2p.c relay.c net.c party.inc
voicefx.c vocals.c shrink.c songconv.c rbcon.c mega.c rar.c moggdec.c disc_songs.inc disc.c res.c audio.c player.c
plat_sdl.c plat_vita.c'''.split()


def puts(s):
    return [m[1] for m in PUT.finditer(s) if m[1]]


def table():
    out, seen = [], {}
    for n, l in enumerate(open(LINES, encoding='utf-8'), 1):
        l = l.rstrip('\n')
        if not l or l.startswith('#'):
            continue
        c = l.split('|')
        if len(c) != 1 + len(CODES):
            sys.exit('lines.txt:%d: %d columns, not %d' % (n, len(c), 1 + len(CODES)))
        if c[0] in seen:
            sys.exit('lines.txt:%d: again (line %d)' % (n, seen[c[0]]))
        seen[c[0]] = n
        out.append((n, c))
    return out


def check(n, en, to, code):
    want, have = puts(en), puts(to)
    named = [int(x) for x in re.findall(r'\{(\d+)', to)]
    if any(k < 1 or k > len(want) for k in named):
        sys.exit('lines.txt:%d (%s): {%d} of %d' % (n, code, max(named), len(want)))
    # in order, a plural's own letters ("%d song%s") may be left to {2?..}
    for k, h in enumerate(have):
        w = want[k] if k < len(want) else None
        if w is None or (h in 'sST') != (w in 'sc'):
            sys.exit('lines.txt:%d (%s): %%%s where the English has %s' % (n, code, h, w and '%' + w))
    ends = [bool(m.start() and en[m.start() - 1].isalpha() and m[1] == 's') for m in PUT.finditer(en) if m[1]]
    lost = [k + 1 for k in range(len(have), len(want)) if k + 1 not in named and not ends[k]]
    if lost:
        sys.exit('lines.txt:%d (%s): nothing for %s' % (n, code, lost))
    if sorted(re.findall(r'\{[A-Z]+\}', en)) != sorted(re.findall(r'\{[A-Z]+\}', to)):
        sys.exit('lines.txt:%d (%s): its buttons' % (n, code))
    odd = [c for c in to if ord(c) > 255 and c not in 'œŒ']
    if odd:
        sys.exit('lines.txt:%d (%s): %s is in none of the fonts' % (n, code, odd[0]))


def make():
    rows = table()
    for i, code in enumerate(CODES):
        out = ['// made by tools/lang.py from tools/lang/lines.txt', 'static const LangLine lang_%s[] = {' % code]
        for n, c in rows:
            to = c[i + 1]
            if not to:
                continue                # (one that's the same in both stays: "Chorus Encore" isn't a "Chorus %s")
            check(n, c[0], to, code)
            q = [x.replace('\\', '\\\\').replace('"', '\\"') for x in (c[0].strip(' '), to.strip(' ') if not puts(c[0]) else to)]
            if not puts(c[0]):          # (nothing's put in, but its source is a pattern all the same: "20%%" there is "20%" on the screen, and that's what's looked up. The pedals' prices were in English in every language)
                q = [x.replace('%%', '%') for x in q]
            if puts(c[0]):
                q[0] = c[0].replace('\\', '\\\\').replace('"', '\\"')
            out.append('    {"%s", "%s"},' % tuple(q))
        out.append('};\n')
        with open(os.path.join(ROOT, 'src', 'lang_%s.inc' % code), 'w', encoding='utf-8') as f:
            f.write('\n'.join(out))
        print('%s: %d lines' % (code, len(out) - 3))


def literals(src):
    out, i, line = [], 0, 1
    while i < len(src):
        c = src[i]
        if c == '\n':
            line += 1
        elif src.startswith('//', i):
            i = src.find('\n', i)
            if i < 0:
                break
            continue
        elif src.startswith('/*', i):
            j = src.find('*/', i) + 2
            line += src.count('\n', i, j)
            i = j
            continue
        elif c == "'":
            i += 1
            while src[i] != "'":
                i += 2 if src[i] == '\\' else 1
        elif c == '"':
            j, s = i + 1, ''
            while src[j] != '"':
                k = 2 if src[j] == '\\' else 1
                s += src[j:j + k]
                j += k
            if out and re.fullmatch(r'(\s|//[^\n]*\n)*', src[out[-1][2]:i]):
                out[-1] = (out[-1][0], out[-1][1], j + 1, out[-1][3] + s)
            else:
                out.append((line, i, j + 1, s))
            i = j + 1
            continue
        i += 1
    return out


def called(src, at):
    depth = 0
    for q in range(at - 1, max(0, at - 400), -1):
        c = src[q]
        if c == ')':
            depth += 1
        elif c == '(':
            if depth:
                depth -= 1
            else:
                m = re.search(r'(\w+)\s*$', src[max(0, q - 60):q])
                return m[1] if m else ''
        elif c in ';{}' and not depth:
            return ''
    return ''


def missing():
    have = {c[0].strip(' ') for _, c in table()}
    upper = {h.upper() for h in have}
    for f in FILES:
        s = open(os.path.join(ROOT, 'src', f), encoding='utf-8', errors='replace').read()
        at = s.find('static void news_screen(void)')         # (what's new: only the newest are put into other languages)
        if at > 0:
            a = s.index('lines[] = {', at)
            b = s.index('    };', a)
            s = s[:a] + '\n' * s.count('\n', a, b) + s[b:]
        for line, a, b, t in literals(s):
            t = t.replace('\\"', '"').replace("\\'", "'").replace('\\\\', '\\')
            bare = re.sub(r'\{[A-Z]+\}', '', PUT.sub('', t))
            if called(s, a) in CALLS or s[s.rfind('\n', 0, a) + 1:a].lstrip().startswith('#') or '\\' in t:
                continue
            if not re.search(r'[A-Za-z]{2}', bare) or not re.search(r'[A-Z]|[a-z]{2} [a-z]{2}', bare):
                continue
            if re.search(r'https?://|\.\w{2,4}$|GHV_|DATA/|^[A-Z_0-9]+$', t) and ' ' not in t.strip():
                continue
            # (one there in capitals alone doesn't do for small letters: Classic's menus had Band Member and Modifiers in English)
            if t.strip(' ') not in have and (t.strip(' ').upper() not in upper or (t != t.upper() and ' ' in t.strip() and t.strip(' ').upper() in have)):
                print('%s:%d: %s' % (f, line, t))


if __name__ == '__main__':
    missing() if '--missing' in sys.argv else make()

#!/bin/bash
# send.py app against a pretend console: a picture drawn anew as large as the old one (1303's title had 1301's logo: only the sizes were looked at), a send cut off half way, the home screen's own copies.
# Exit 0: all as it should be.   tools/ps5/send_test.sh        (makes itself a python with pyftpdlib, in build/ftp)
set -u
SEND=$(cd "$(dirname "$0")" && pwd)/send.py; W=$SEND; W=${W%/tools/ps5/send.py}/build/ftp; mkdir -p "$W" && cd "$W" || exit 1
[ -x v/bin/python ] || { python3 -m venv v && v/bin/pip -q install pyftpdlib; } || exit 1
{
rm -rf c a; R=c/data/homebrew/PPSA99477; mkdir -p c/mnt/sandbox/NPXS40000_000 a/PPSA99477/{sce_sys,sce_module,assets/raw} c/user/appmeta/PPSA99477 $R; T=a/PPSA99477
rnd() { head -c $1 /dev/urandom > $2; }
echo '{"contentVersion": "01.001.301"}' > $T/sce_sys/param.json; rnd 900000 $T/eboot.bin; echo x > $T/sce_module/libc.prx; rnd 5000 $T/assets/raw/logo.rgba; rnd 7000 $T/assets/same.bin; for n in icon0.png pic0.dds pic1.dds; do rnd 3000 $T/sce_sys/$n; cp $T/sce_sys/$n c/user/appmeta/PPSA99477/; done
cp -r $T/. $R/; mkdir -p $R/data; echo keep > $R/data/scores.txt
v/bin/python - > ftp2.log 2>&1 <<'P' &
from pyftpdlib.authorizers import DummyAuthorizer as A; from pyftpdlib.handlers import FTPHandler as H; from pyftpdlib.servers import FTPServer as S
import os
class H(H):
    def ftp_STOR(s,f,mode='w'):
        if os.path.exists('cut') and 'logo' in f: return s.respond('426 cut off')
        return super().ftp_STOR(f,mode)
a=A(); a.add_anonymous('c',perm='elradfmwMT'); H.authorizer=a; H.encoding='utf-8'; S(('127.0.0.1',2222),H).serve_forever()
P
F=$!; trap "kill $F; rm -f cut" EXIT; sleep 1; export GHV_FTP_PORT=2222
r() { echo "--- $1"; timeout 60 python3 "$SEND" 127.0.0.1 app $T 2>&1 | sed 's/^/   /'; echo "   exit ${PIPESTATUS[0]}; .sums there: $([ -f $R/.sums ] && echo yes || echo no); all the same: $(diff -rq $T $R | grep -vE "Only in $R|Somente em $R|apenas em" | wc -l) differ"; }
rnd 5000 $T/assets/raw/logo.rgba; rnd 3000 $T/sce_sys/pic0.dds; rnd 900000 $T/eboot.bin
r "a new logo and picture, as large as the old; nobody's marks yet"
r "again: nothing's new"
rnd 5000 $T/assets/raw/logo.rgba; r "a new logo again, with the marks there"
rnd 5000 $T/assets/raw/logo.rgba; touch cut; r "cut off"; rm cut; r "and once more"
for n in icon0.png pic0.dds pic1.dds; do cmp $T/sce_sys/$n c/user/appmeta/PPSA99477/$n && echo "   the home screen's $n is the new one"; done; cat $R/data/scores.txt
rm -rf c/user/appmeta; r "no home screen's folder"
} | tee said.txt
# (five sends that end well, one that doesn't; nothing differs but after the one cut off; three pictures of the home screen's, what's the player's untouched)
[ "$(grep -c 'exit 0; .sums there: yes; all the same: 0 differ' said.txt)" = 5 ] && [ "$(grep -c 'exit 1; .sums there: no; all the same: 1 differ' said.txt)" = 1 ] && [ "$(grep -c 'is the new one' said.txt)" = 3 ] && grep -qx keep said.txt && echo "ok   the PS5's sender" && exit 0
echo "FAIL the PS5's sender"; exit 1

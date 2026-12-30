"""Stage Dive PS5 updates. A paired game makes a request, then exits before installation."""
import contextlib
import fcntl
import hashlib
import http.server
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import tempfile
import time

os.environ.pop('GHV_PS5_ROOT', None)
import releases
import send

STATE = Path(os.environ.get('XDG_STATE_HOME', Path.home()/'.local/state'))/'stage-dive'
PAIR = STATE/'ps5-pair.json'
RECOVERY = Path.home()/'PS3-Recovery'
PORT = 18271
UNIT = 'stage-dive-updates.service'


def notify(message):
    print(message, flush=True)
    with contextlib.suppress(OSError, subprocess.TimeoutExpired):
        subprocess.run(['notify-send', 'Stage Dive • PS5', message], timeout=4)


def read(f, name):
    data = send.fetch(f, send.ROOT+'/'+name)
    if data is None:
        raise RuntimeError('Missing PS5 file: '+name)
    return data


def idle(f):
    if not send.closed(f) or send.stage_blockers(send.others(f)):
        raise RuntimeError('PS5 ocupado. Nenhum arquivo aberto pode ser substituído.')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def transfer(host, path, name):
    with contextlib.closing(send.connect(host)) as f:
        idle(f)
    if not send.put_all(host, [(str(path), name)], send.ROOT, hands=1):
        raise RuntimeError('Falha no envio de '+name)
    with contextlib.closing(send.connect(host)) as f:
        if digest(read(f, name)) != digest(path.read_bytes()):
            raise RuntimeError('Falha na verificação de '+name)


def install(host, n, source=None, ticket=None):
    app, sums = releases.checked(n)
    with contextlib.closing(send.connect(host)) as f:
        idle(f)
        param = read(f, 'sce_sys/param.json')
        current = releases.metadata(param)
        if current > n or (source is not None and current != source):
            raise RuntimeError('A versão no PS5 mudou. Atualização cancelada.')
        if ticket and read(f, 'data/pc-request.txt') != ticket:
            raise RuntimeError('Pedido expirado.')
        if current == n and digest(read(f, 'eboot.bin')) == sums['eboot.bin']:
            return
        old = releases.manifest(current)
        if current in (1316, 1317):
            old = RECOVERY/f'{current}.json'
        before = json.loads(old.read_text()) if old.exists() else {}
        root = Path.home()/'ps5-backup/logs'
        root.mkdir(parents=True, exist_ok=True)
        backup = Path(tempfile.mkdtemp(prefix=time.strftime('%Y%m%d-%H%M%S-stage-'), dir=root))
        print('Backup:', backup, flush=True)
        for name in ['data/log.txt', 'data/log_prev.txt', 'data/starting.txt']:
            data = send.fetch(f, send.ROOT+'/'+name)
            if data:
                (backup/Path(name).name).write_bytes(data)
        exe = read(f, 'eboot.bin')
        (backup/'eboot.bin').write_bytes(exe)
        (backup/'param.json').write_bytes(param)
        # Trust the old inventory only when both version and executable match.
        if before.get('eboot.bin') != digest(exe) or before.get('sce_sys/param.json') != digest(param):
            before = {}
        changed = {r for r in sums if before.get(r) != sums[r]}
        if not before:
            # A fresh baseline requires a full comparison, never a blind patch.
            changed = {r for r in sums if digest(send.fetch(f, send.ROOT+'/'+r) or b'') != sums[r]}
        ordered = sorted(changed - set(send.LAST)) + [r for r in send.LAST if r in changed]
        previous = {}
        for name in ordered:
            if name in ('eboot.bin','sce_sys/param.json'):
                previous[name] = backup/Path(name).name
                continue
            data = send.fetch(f, send.ROOT+'/'+name)
            if data is not None:
                path = backup/'files'/name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
                previous[name] = path
    touched = []
    try:
        for name in ordered:
            if digest((app/name).read_bytes()) != sums[name]:
                raise RuntimeError('Pacote modificado durante a atualização.')
            touched.append(name)
            transfer(host, app/name, name)
    except Exception:
        print('Tentando restaurar o backup:', backup, flush=True)
        for name in reversed(touched):
            if name in previous:
                transfer(host, previous[name], name)
            else:
                with contextlib.closing(send.connect(host)) as f:
                    idle(f)
                    if send.fetch(f, send.ROOT+'/'+name) is not None:
                        f.delete(send.ROOT+'/'+name)
        raise
    print(f'Build {n}: {len(ordered)} arquivos enviados e conferidos.', flush=True)


def queue_install(host, source, n, ticket):
    with (STATE/'transfer.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        with contextlib.closing(send.connect(host)) as f:
            if read(f, 'data/pc-request.txt') != ticket:
                raise RuntimeError('Pedido não confirmado pelo PS5.')
        yield
        deadline = time.monotonic()+150
        while time.monotonic() < deadline:
            time.sleep(3)
            with contextlib.closing(send.connect(host)) as f:
                if not send.closed(f):
                    continue
                idle(f)
            time.sleep(2)
            install(host, n, source, ticket)
            notify(f'Build {n} instalada e conferida. Pode abrir o Stage Dive.')
            return
        raise RuntimeError('Stage Dive ainda aberto. Instalação cancelada.')


class Handler(http.server.BaseHTTPRequestHandler):
    timeout = 8

    def reply(self, code, data=b''):
        self.send_response(code)
        self.send_header('Content-Length', str(len(data)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(data)
        self.wfile.flush()

    def do_GET(self):
        match = re.fullmatch(r'/version/([0-9]{1,9})', self.path)
        if not match:
            return self.reply(404)
        source = int(match[1])
        n = releases.latest()
        if source >= n:
            return self.reply(204)
        token = secrets.token_hex(16)
        self.server.offer = (source, n, token.encode(), time.monotonic()+3600)
        self.reply(200, f'{n} {token}'.encode())

    def do_POST(self):
        offer = self.server.offer
        if not offer or self.headers.get('Content-Length') != '32':
            return self.reply(409)
        source, n, token, expires = offer
        if (self.path != f'/install/{source}' or time.monotonic() > expires or
                self.rfile.read(32) != token or n != releases.latest()):
            return self.reply(409)
        job = queue_install(self.server.peer, source, n, token)
        with contextlib.closing(job):
            try:
                next(job)
            except Exception as exc:
                print(exc, flush=True)
                return self.reply(503)
            self.server.offer = None
            self.reply(200, b'queued')
            try:
                next(job, None)
            except Exception as exc:
                notify('Falha na atualização do PS5: '+str(exc))


class Server(http.server.HTTPServer):
    offer = None

    def verify_request(self, request, client_address):
        return client_address[0] == self.peer


def setup():
    n = releases.latest()
    if not n:
        raise RuntimeError('Nenhum pacote local disponível.')
    where = Path.home()/'.local/bin/ps5-where'
    host = subprocess.run([where], capture_output=True, text=True).stdout.strip()
    if not host:
        raise RuntimeError('PS5 sem conexão FTP.')
    with contextlib.closing(send.connect(host)) as f:
        send.stop_if_busy(send.stage_blockers(send.others(f)))
        idle(f)
        local = f.sock.getsockname()[0]
        peer = f.sock.getpeername()[0]
        for ip in (local, peer):
            if not any(ipaddress.ip_address(ip) in ipaddress.ip_network(net)
                       for net in ('192.168.0.0/16','10.0.0.0/8','172.16.0.0/12')):
                raise RuntimeError('Use a rede local do PS5.')
    install(peer, n)
    with tempfile.TemporaryDirectory() as tmp:
        address = Path(tmp)/'pc-update.txt'
        address.write_text(local+'\n')
        transfer(peer, address, 'data/pc-update.txt')
    PAIR.write_text(json.dumps([local, peer]))
    subprocess.run(['systemctl','--user','daemon-reload'], check=True)
    subprocess.run(['systemctl','--user','enable',UNIT], check=True)
    subprocess.run(['systemctl','--user','restart',UNIT], check=True)
    time.sleep(1)
    subprocess.run(['systemctl','--user','is-active','--quiet',UNIT], check=True)
    notify(f'Stage Dive {n} no PS5. Atualizações pelo menu ativadas.')


if __name__ == '__main__':
    os.umask(0o077)
    STATE.mkdir(parents=True, exist_ok=True)
    if sys.argv[1:] == ['serve']:
        local, peer = json.loads(PAIR.read_text())
        with Server((local, PORT), Handler) as server:
            server.peer = peer
            server.serve_forever()
    elif sys.argv[1:] == ['setup']:
        setup()
    else:
        sys.exit('Use setup or serve')

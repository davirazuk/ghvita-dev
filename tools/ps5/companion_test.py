"""Offline, run with python3 tools/ps5/companion_test.py."""
import io
import json
from pathlib import Path
from types import SimpleNamespace
import tempfile
import unittest
from unittest.mock import patch
import companion as c
from companion import releases, send


class Console:
    def __init__(self):
        self.files = {}
        self.open = False
        self.fail = None
        self.writes = []

    def close(self):
        pass

    def cwd(self, path):
        assert path == '/mnt/sandbox'

    def retrlines(self, cmd, cb):
        for n in ['PPSA99059_000','PPSA99059_001','PPSA99059_002'] + (['PPSA99477_000'] if self.open else []):
            cb('drwxrwxrwx 1 root root 12 Dec 29 00:01 '+n)

    def put(self, host, jobs, root, hands):
        assert not self.open and root == send.ROOT
        for path, name in jobs:
            self.writes.append(name)
            self.files[name] = Path(path).read_bytes()
            if name == self.fail:
                self.fail = None
                self.files[name] = b'cut'
        return True


class Request:
    def __init__(self, data):
        self.reader, self.writer = io.BytesIO(data), io.BytesIO()
        self.writer.close = lambda: None

    def makefile(self, mode, *args):
        return self.reader if 'r' in mode else self.writer

    def sendall(self, data):
        self.writer.write(data)

    def settimeout(self, timeout):
        pass


class Update(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        home = Path(tmp.name)
        self.console = Console()
        self.server = SimpleNamespace(peer='192.168.1.2', offer=None)
        self.enterContext(patch.object(Path, 'home', return_value=home))
        self.enterContext(patch.object(c, 'STATE', home))
        self.enterContext(patch.object(releases, 'BUILD', home/'build'))
        self.enterContext(patch.object(send, 'connect', return_value=self.console))
        self.enterContext(patch.object(send, 'put_all', self.console.put))
        self.enterContext(patch.object(send, 'fetch', side_effect=lambda f,p: f.files.get(p.removeprefix(send.ROOT+'/'))))
        self.enterContext(patch.object(c.time, 'sleep'))
        self.notice = self.enterContext(patch.object(c, 'notify'))
        for n in (1318,1319):
            files = {'eboot.bin':str(n).encode(), 'sce_sys/param.json':json.dumps(
                {'titleId':releases.TITLE,'contentVersion':releases.content(n)}).encode(),
                'assets/logo': b'image', '.tree':b'assets/logo', 'sce_module/libc.prx':b'lib'}
            for name, data in files.items():
                p = releases.folder(n)/name
                p.parent.mkdir(exist_ok=True,parents=True)
                p.write_bytes(data)
            releases.record(n)
            if n == 1318:
                self.console.files = files.copy()
        self.console.files['data/scores.txt'] = b'keep'
        self.before = self.console.files.copy()

    def request(self, path, body=b''):
        method = 'POST' if body else 'GET'
        r = Request(f'{method} /{path} HTTP/1.0\r\nContent-Length: {len(body)}\r\n\r\n'.encode()+body)
        c.Handler(r, (self.server.peer, 1), self.server)
        header, data = r.writer.getvalue().split(b'\r\n\r\n')
        return int(header.split()[1]), data

    def test_request(self):
        self.assertTrue(c.Server.verify_request(self.server,None,(self.server.peer,1)))
        self.assertFalse(c.Server.verify_request(self.server,None,('192.168.1.3',1)))
        self.assertEqual(self.request('version/1319')[0],204)
        status, offer = self.request('version/1318')
        self.assertEqual(status,200)
        version, ticket = offer.split()
        self.assertEqual(version,b'1319')
        self.assertEqual(self.request('install/1318',b'x'*32)[0],409)
        self.assertEqual(self.request('install/1318',ticket)[0],503)
        self.assertFalse(self.console.writes)
        self.console.files['data/pc-request.txt'] = ticket
        self.console.open = True
        def wait(seconds):
            if seconds == 3 and c.time.sleep.call_count == 2:
                self.console.open = False
        c.time.sleep.side_effect = wait
        self.assertEqual(self.request('install/1318',ticket),(200,b'queued'))
        self.assertEqual(self.request('install/1318',ticket)[0],409)
        self.assertEqual(self.console.writes,['eboot.bin','sce_sys/param.json'])
        self.assertEqual(self.console.files['data/scores.txt'],b'keep')
        self.assertEqual(self.console.files['eboot.bin'],b'1319')
        self.notice.assert_called_once()

    def test_pair(self):
        self.console.sock = SimpleNamespace(getsockname=lambda:('192.168.1.4', 1200),
                                            getpeername=lambda:(self.server.peer, 2121))
        with patch.object(c, 'PAIR', c.STATE/'pair.json'), patch.object(c.subprocess, 'run') as run:
            run.return_value.stdout = self.server.peer
            c.setup()
            self.assertEqual(json.loads(c.PAIR.read_text()), ['192.168.1.4', self.server.peer])
            self.assertEqual(self.console.files['data/pc-update.txt'], b'192.168.1.4\n')
            self.assertEqual(self.console.files['eboot.bin'], b'1319')
            self.assertEqual(run.call_args_list[-1].args[0][-1], c.UNIT)

    def test_rollback(self):
        self.console.fail = 'sce_sys/param.json'
        with self.assertRaises(RuntimeError): c.install('test',1319)
        self.assertEqual(self.console.files,self.before)

    def test_busy_or_bad(self):
        self.console.open = True
        with self.assertRaises(RuntimeError): c.install('test',1319)
        self.console.open = False
        (releases.folder(1319)/'eboot.bin').write_bytes(b'bad')
        with self.assertRaises(ValueError): c.install('test',1319)
        self.assertFalse(self.console.writes)


if __name__ == '__main__':
    unittest.main()

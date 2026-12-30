"""Local numbered Stage Dive builds. Only completed builds have a manifest."""
import json
from pathlib import Path
import send

BUILD = Path(__file__).resolve().parents[2] / 'build'
TITLE = 'PPSA99477'


def content(n):
    return f'{1+n//1000000:02}.{n//1000%1000:03}.{n%1000:03}'


def metadata(raw):
    info = json.loads(raw.decode('utf-8-sig'))
    if info['titleId'] != TITLE:
        raise ValueError('Wrong title')
    a, b, c = map(int, info['contentVersion'].split('.'))
    n = (a - 1)*1000000 + b*1000 + c
    if n < 1 or content(n) != info['contentVersion']:
        raise ValueError('Invalid build')
    return n


def folder(n):
    return BUILD / f'ps5-{n}' / TITLE


def manifest(n):
    return folder(n).parent / 'stage-dive.sha256.json'


def inspect(app, n):
    if metadata((app/'sce_sys/param.json').read_bytes()) != n:
        raise ValueError('Unexpected package version')
    if any(p.is_symlink() for p in app.rglob('*')):
        raise ValueError('Link in package')
    sums = send.sums(app)
    if not {'eboot.bin', 'sce_module/libc.prx', 'sce_sys/param.json', '.tree'} <= sums.keys():
        raise ValueError('Incomplete build')
    if not any(r.startswith('assets/') for r in sums) or any(
            not r.startswith(('assets/', 'sce_module/', 'sce_sys/')) and r not in ('.tree', 'eboot.bin')
            for r in sums):
        raise ValueError('Unexpected package contents')
    return sums


def record(n):
    out = manifest(n)
    tmp = out.with_suffix('.tmp')
    tmp.write_text(json.dumps(inspect(folder(n), n), sort_keys=True))
    tmp.replace(out)


def latest():
    return max((int(p.parent.name[4:]) for p in BUILD.glob('ps5-*/stage-dive.sha256.json')
                if p.parent.name[4:].isdigit() and int(p.parent.name[4:]) >= 1318), default=0)


def checked(n):
    app = folder(n)
    sums = json.loads(manifest(n).read_text())
    if inspect(app, n) != sums:
        raise ValueError(f'Build {n} changed after packaging')
    return app, sums

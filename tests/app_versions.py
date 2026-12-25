"""End-to-end version selection using local GitHub responses and release assets."""
from hashlib import sha256
import json
from zipfile import ZipFile, ZIP_DEFLATED


def verify(run, source, release, url, nro, install_root, standalone):
    prefix = 'https://github.com/test/fixtures/releases/download/'
    app = 'version-test'
    active = install_root / app / ('version-test.nro' if standalone else 'launcher.nro')
    latest, first, second = [release / f'page-{page}.json' for page in range(3)]

    def build(version, zipped=False):
        binary = nro[:-8] + version.encode().ljust(8, b' ')
        tag = 'v' + version
        name = 'test-nx2-' + version + ('.zip' if zipped else '.nro')
        file = release / name
        if zipped:
            with ZipFile(file, 'w', compression=ZIP_DEFLATED) as archive:
                archive.writestr('app/test.nro', binary)
                archive.writestr('app/theme.bin', version)
        else:
            file.write_bytes(binary)
        data = file.read_bytes()
        asset = dict(name=name, size=len(data), digest='sha256:' + sha256(data).hexdigest(),
                     browser_download_url=prefix + tag + '/' + name)
        metadata = dict(tag_name=tag, prerelease=False, draft=False, assets=[asset])
        kind = 'nro-zip' if zipped else 'nro'
        rows = (f'app\t{app}\t{kind}\t{version}\tVersion test\tTest\tTools\tTest.\n'
                f'file\t{len(binary)}\t{sha256(binary).hexdigest()}\tlauncher.nro\n')
        if zipped:
            rows += f'zip\t{len(data)}\t{sha256(data).hexdigest()}\tapp/test.nro\n'
        return rows + f'github\t{asset["browser_download_url"]}\n', metadata, binary

    for zipped in (False, True):
        old, old_meta, old_bytes = build('1.1', zipped)
        middle, middle_meta, middle_bytes = build('1.2', zipped)
        current, current_meta, current_bytes = build('1.10', zipped)
        _, future, _ = build('2.0', zipped)
        future['prerelease'] = True
        source.write_text('IZSTORE4\n' + old + middle + old)
        run('fetch-list', url, code=1)
        source.write_text('IZSTORE4\n' + old + middle)
        run('fetch-list', url)
        assert run('list').strip().endswith('\t1.2')
        assert [r.split('\t')[0] for r in run('versions', app).splitlines()] == ['1.2', '1.1']
        # A publisher may drop dots in the version portion of the asset name.
        if not zipped:
            def compact(rows, meta, version):
                name = meta['assets'][0]['name']
                target = name.replace('nx2-' + version, 'nx2-v' + version.replace('.', ''))
                return rows.replace(name, target), json.loads(json.dumps(meta).replace(name, target))
            compact_rows, _ = compact(middle, middle_meta, '1.2')
            _, compact_meta = compact(old, old_meta, '1.1')
            source.write_text('IZSTORE4\n' + compact_rows)
            run('fetch-list', url)
            first.write_text(json.dumps([compact_meta]))
            assert [r.split('\t')[0] for r in run('versions', app).splitlines()] == ['1.2', '1.1']
            source.write_text('IZSTORE4\n' + old + middle)
            run('fetch-list', url)
        first.write_text(json.dumps([current_meta, middle_meta, old_meta, future]))
        latest.write_text(json.dumps(current_meta))
        assert 'Installed 1.10' in run('install', app)
        assert active.read_bytes() == current_bytes
        assert 'newer version' in run('raw-install', app, code=1)
        assert active.read_bytes() == current_bytes
        source.write_text('IZSTORE4\n' + current)
        run('fetch-list', url)
        # A different platform, draft, incorrect URL or missing digest must be ignored.
        _, invalid, _ = build('1.9', zipped)
        asset, = invalid['assets']
        skipped = [dict(invalid, draft=True), dict(invalid, assets=[dict(asset, digest=None)]),
                   dict(invalid, assets=[dict(asset, name='other.nro')]),
                   dict(invalid, assets=[dict(asset, browser_download_url=asset['browser_download_url'].replace('test/', 'other/'))])]
        first.write_text(json.dumps([current_meta, future, middle_meta] + skipped + [dict(invalid, assets=[])] * 13))
        second.write_text(json.dumps([old_meta]))
        options = [row.split('\t')[:2] for row in run('versions', app).splitlines()]
        assert options == [['1.10','stable'], ['1.2','stable'], ['1.1','stable'], ['2.0','preview']], options
        saved = active.parent / 'personal.cfg'
        saved.write_bytes(b'user data')
        original = release / old_meta['assets'][0]['name']
        data = original.read_bytes()
        original.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        assert 'SHA-256' in run('install-version', app, '1.1', code=1)
        assert active.read_bytes() == current_bytes
        original.write_bytes(data)
        assert 'Rolled back to 1.1' in run('install-version', app, '1.1')
        assert active.read_bytes() == old_bytes and saved.read_bytes() == b'user data'
        assert run('updates').strip() == app
        if zipped:
            assert (active.parent / 'theme.bin').read_text() == '1.1'
        latest.write_text('{')
        assert 'Used catalog version' in run('install', app)
        assert active.read_bytes() == current_bytes
        assert 'Rolled back to 1.2' in run('install-version', app, '1.2')
        assert active.read_bytes() == middle_bytes
        latest.write_text(json.dumps(future))
        assert 'Updated to 1.10' in run('install', app)
        assert active.read_bytes() == current_bytes and not run('updates')
        assert saved.read_bytes() == b'user data'
        run('remove', app)
        assert not active.exists()
        for page in (latest, first, second):
            page.unlink()

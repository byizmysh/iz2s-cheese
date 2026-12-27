"""End-to-end version selection using local GitHub responses and release assets."""
from hashlib import sha256
import json
import os
from unittest.mock import patch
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
        # The newest release can be for another hardware variant. Automatic
        # install can still find the newer compatible stable build on page one.
        latest.write_text(json.dumps(dict(current_meta,tag_name='v3.0',assets=[])))
        assert 'Installed 1.10' in run('install', app)
        assert active.read_bytes() == current_bytes
        run('remove',app)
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
        for bad in ('[', 'null', json.dumps([old_meta,None]), json.dumps([old_meta])[:-1] + ',broken]',
                    json.dumps([old_meta]*21), ' ' * (2*1024*1024+1)):
            first.write_text(bad)
            assert [r.split('\t')[0] for r in run('versions',app).splitlines()] == ['1.10']
        first.write_text(json.dumps([current_meta, future, middle_meta] + skipped + [dict(invalid, assets=[])] * 13))
        second.write_text('[{}')
        assert [r.split('\t')[0] for r in run('versions',app).splitlines()] == ['1.10','1.2','2.0']
        second.write_text(json.dumps([old_meta]))
        options = [row.split('\t')[:2] for row in run('versions', app).splitlines()]
        assert options == [['1.10','stable'], ['1.2','stable'], ['1.1','stable'], ['2.0','preview']], options
        # A valid archive checksum cannot establish the inner NRO path or
        # compatibility. Verify the executable before touching live files.
        payload = release / asset['name']
        if zipped:
            with ZipFile(payload,'w') as archive:
                archive.writestr('changed/app.nro',old_bytes)
        else:
            payload.write_bytes(b'not an NRO')
        wrong_data=payload.read_bytes()
        wrong_meta=dict(invalid,assets=[dict(asset,size=len(wrong_data),
                         digest='sha256:'+sha256(wrong_data).hexdigest())])
        second.write_text(json.dumps([wrong_meta,old_meta]))
        run('install-version',app,'1.9',code=1)
        assert active.read_bytes()==current_bytes
        saved = active.parent / 'personal.cfg'
        saved.write_bytes(b'user data')
        original = release / old_meta['assets'][0]['name']
        data = original.read_bytes()
        original.unlink()
        assert 'missing' in run('install-version',app,'1.1',code=1)
        assert active.read_bytes()==current_bytes
        original.write_bytes(data[:len(data)//2])
        run('install-version',app,'1.1',code=1)
        assert active.read_bytes()==current_bytes
        original.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        assert 'SHA-256' in run('install-version', app, '1.1', code=1)
        assert active.read_bytes() == current_bytes
        original.write_bytes(data)
        # Reset before publishing, in the middle of replacement and after
        # the last rename but before the commit. Verify on the *cached* start.
        directory = active.parent
        def check_active(version, binary):
            for _ in range(2):
                assert run('cached-state').strip() == app + '\t' + version
                assert active.read_bytes() == binary and saved.read_bytes() == b'user data'
                if zipped:
                    assert (directory / 'theme.bin').read_text() == version
            assert not list(directory.glob('.izstore-z*'))
            assert len(list(directory.glob('.izstore-*.tsv'))) == (2 if zipped else 1)
        with patch.dict(os.environ, IZ_STORE_TEST_CANCEL_VERSION='1'):
            assert 'cancel' in run('install-version',app,'1.1',code=1).lower()
        check_active('1.10', current_bytes)
        with patch.dict(os.environ, IZ_STORE_TEST_CHANGED_VERSION='1'):
            assert 'version changed' in run('install-version',app,'1.1',code=1)
        check_active('1.10', current_bytes)
        for point in ['.izstore-z0.tmp' if zipped else '.izstore-z1.tmp', '.izstore-zip.apply', '.izstore-z0.bak', active.name]:
            with patch.dict(os.environ, IZ_STORE_TEST_RENAME=point):
                run('install-version', app, '1.1', code=77)
            check_active('1.10', current_bytes)
        # A second interruption while recovering should be safe to repeat.
        with patch.dict(os.environ, IZ_STORE_TEST_RENAME=active.name):
            run('install-version', app, '1.1', code=77)
        with patch.dict(os.environ, IZ_STORE_TEST_RENAME='.izstore-zip.plan'):
            run('cached-state', code=77)
        check_active('1.10', current_bytes)
        for point in [active.name, '.izstore-zip.done']:
            with patch.dict(os.environ, IZ_STORE_TEST_RENAME=point, IZ_STORE_TEST_ENOSPC='1'):
                run('install-version', app, '1.1', code=1)
            check_active('1.10', current_bytes)
        with patch.dict(os.environ, IZ_STORE_TEST_FS_BYTES='1'):
            assert 'Not enough SD space' in run('install-version',app,'1.1',code=1)
        check_active('1.10', current_bytes)
        # Once the done marker exists, both the app and receipt are new.
        with patch.dict(os.environ, IZ_STORE_TEST_RENAME='.izstore-zip.done'):
            run('install-version',app,'1.1',code=77)
        check_active('1.1', old_bytes)
        assert 'Updated to 1.10' in run('install', app)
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

    # The enclosing release directory changes, but the chosen SD path stays fixed.
    rows, _, _ = build('3.0', True)
    sd_path = 'sdcard/switch/version-test/version-test.nro'
    source.write_text('IZSTORE4\n' + rows.replace('app/test.nro', 'demo-3.0/' + sd_path))
    run('fetch-list', url)
    _, meta, binary = build('3.1', True)
    asset, = meta['assets']
    for size, count in [(1363198599, 2), (4294967295, 2), (4294967296, 1)]:
        first.write_text(json.dumps([dict(meta, assets=[dict(asset, size=size)])]))
        assert len(run('versions', app).splitlines()) == count
    archive_path = release / asset['name']
    with ZipFile(archive_path, 'w', compression=ZIP_DEFLATED) as archive:
        archive.writestr('demo-3.1/' + sd_path, binary)
        archive.writestr('demo-3.1/pc/readme.txt', 'PC only')
    asset.update(size=archive_path.stat().st_size,
                 digest='sha256:' + sha256(archive_path.read_bytes()).hexdigest())
    latest.write_text(json.dumps(meta))
    assert 'Installed 3.1' in run('install', app)
    sd = install_root.parent if standalone else install_root.parent.parent
    assert (sd / 'switch/version-test/version-test.nro').read_bytes() == binary
    run('remove', app)
    latest.unlink()
    first.unlink()

    # Two tags can have the exact same binary. Version and rollback state
    # must still change, including after a cold start.
    first_release, _, binary = build('1.0')
    same = first_release.replace('\t1.0\t','\t2.0\t').replace('/v1.0/', '/v2.0/')
    source.write_text('IZSTORE4\n' + first_release + same)
    run('fetch-list',url)
    assert 'Installed 2.0' in run('install',app)
    assert 'Rolled back to 1.0' in run('install-version',app,'1.0')
    assert run('cached-state').strip() == app + '\t1.0' and run('updates').strip()==app
    assert 'Updated to 2.0' in run('install',app)
    assert active.read_bytes()==binary and not run('updates')
    run('remove',app)

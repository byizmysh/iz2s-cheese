"""Integration cases shared by the IZ2S and standalone host builds in check.py."""
import hashlib
import os
from pathlib import Path
from unittest.mock import patch
from zipfile import ZIP_DEFLATED, ZipFile


def sha(data):
    return hashlib.sha256(data).hexdigest()


def verify(run, source, release, url, nro, install_root, standalone, settings_dir):
    base = 'https://github.com/test/fixtures/releases/download/v1/'
    archive = release / 'bundle.zip'
    member = 'bundle/demo/demo.nro'
    live = install_root / 'demo'
    active = live / ('demo.nro' if standalone else 'launcher.nro')
    save = live / 'save.dat'

    def wrap(resources, exe=nro):
        with ZipFile(archive, 'w', compression=ZIP_DEFLATED) as z:
            z.writestr(member, exe)
            for name, data in resources.items():
                z.writestr('bundle/demo/' + name, data)

    def app(kind, version):
        return f'app\tdemo\t{kind}\t{version}\tDemo\tAuthor\tTools\tTest.\n'

    def zip_rows(version, exe=nro):
        digest = hashlib.sha256()
        with archive.open('rb') as f:
            for chunk in iter(lambda: f.read(1024*1024), b''):
                digest.update(chunk)
        return (app('nro-zip', version) + f'file\t{len(exe)}\t{sha(exe)}\tlauncher.nro\n'
                + f'zip\t{archive.stat().st_size}\t{digest.hexdigest()}\t{member}\n' + f'github\t{base}bundle.zip\n')

    def direct_rows(version, exe):
        (release / 'demo.nro').write_bytes(exe)
        return (app('nro', version) + f'file\t{len(exe)}\t{sha(exe)}\tlauncher.nro\n'
                + f'github\t{base}demo.nro\n')

    def fetch(rows, code=0):
        source.write_text('IZSTORE4\n' + rows)
        return run('fetch-list', url, code=code)

    def clean():
        assert not list(live.glob('.izstore-z*')) and not (live / '.izstore-member.tmp').exists()

    exe2 = nro[:-2] + b'X2'
    wrap({'res/help.txt': b'help', 'prefs.cfg': b'original', 'old.dat': b'obsolete',
          'same.dat': b'same', 'changed.dat': b'old!'})
    zipped, direct = zip_rows('1'), direct_rows('2', exe2)
    for rows in (zipped + direct, direct + zipped):
        fetch(rows)
        assert len(run('list').splitlines()) == 1
        assert 'Installed 2' in run('install', 'demo')
        assert active.read_bytes() == exe2 and not (live / 'prefs.cfg').exists()
        assert 'Rolled back to 1' in run('install-version', 'demo', '1')
        assert active.read_bytes() == nro and (live / 'prefs.cfg').read_bytes() == b'original'
        assert 'Updated to 2' in run('install', 'demo')
        assert active.read_bytes() == exe2 and not (live / 'prefs.cfg').exists()
        run('remove', 'demo')

    # Preference also holds when direct NRO and ZIP come from different sources.
    local = install_root / 'iz2s-cheese' / 'catalog' / 'catalog.tsv'
    settings = settings_dir / 'settings.txt'
    for on_sd, online in ((direct,zipped), (zipped,direct)):
        local.write_text('IZSTORE4\n' + on_sd)
        fetch(online)
        settings.write_text('IZCATALOGS3\nsd-on\n1\t' + url + '\n')
        assert run('list').strip().endswith('\t2')
    local.unlink()
    fetch(zipped)
    run('install', 'demo')
    assert active.read_bytes() == nro and (live / 'res/help.txt').read_bytes() == b'help'
    save.write_bytes(b'user save')
    (live / 'prefs.cfg').write_text('new default')
    unchanged = (live / 'same.dat').stat()
    wrap({'res/help.txt': b'new help', 'prefs.cfg': b'new default', 'new.dat': b'new',
          'same.dat': b'same', 'changed.dat': b'new!'})
    fetch(zip_rows('2'))
    assert run('updates').strip() == 'demo'
    os.environ['IZ_STORE_TEST_CANCEL_UNPACK'] = '1'
    try:
        assert 'cancel' in run('install','demo',code=1).lower()
    finally:
        del os.environ['IZ_STORE_TEST_CANCEL_UNPACK']
    assert (live / 'res/help.txt').read_bytes() == b'help' and not (live / 'new.dat').exists()
    clean()
    run('install', 'demo')
    assert (live / 'res/help.txt').read_bytes() == b'new help' and (live / 'prefs.cfg').read_text() == 'new default'
    assert (live/'changed.dat').read_bytes()==b'new!'
    assert (live/'same.dat').read_bytes()==b'same'
    assert (live/'same.dat').stat().st_ino==unchanged.st_ino
    assert not (live / 'old.dat').exists() and (live / 'new.dat').read_bytes() == b'new'
    assert not run('updates')
    (live / 'new.dat').unlink()
    assert run('updates').strip() == 'demo'
    assert 'Restored 2' in run('install','demo')
    assert (live / 'new.dat').read_bytes() == b'new'
    active.unlink()
    assert run('updates').strip() == 'demo'
    assert 'Restored 2' in run('install','demo')
    assert active.read_bytes() == nro and save.read_bytes() == b'user save'
    clean()

    # Simulate a reset between two renames, then open the catalog twice.
    (live / '.izstore-zip.apply').write_text('1+\tnew.dat\n0+\tpartial.dat\n')
    (live / 'new.dat').rename(live / '.izstore-z0.bak')
    (live / 'new.dat').write_bytes(b'incomplete')
    (live / 'partial.dat').write_bytes(b'partial')
    run('list')
    run('list')
    assert (live / 'new.dat').read_bytes() == b'new' and not (live / 'partial.dat').exists()
    clean()
    # A reset during cleanup must leave any files that appeared at the
    # destination alone. The parent of another queued file is blocked.
    (live / '.izstore-zip.plan').write_text('0+\tforeign.dat\n0+\tblocked/file\n')
    (live / 'foreign.dat').write_bytes(b'foreign')
    (live / '.izstore-z0.tmp').write_bytes(b'rolled-back')
    (live / 'blocked').write_bytes(b'cannot be a directory')
    run('list')
    assert (live / 'foreign.dat').read_bytes() == b'foreign'
    assert (live / 'blocked').read_bytes() == b'cannot be a directory'
    clean()
    for name in ('../escape', '/absolute', 'LaUnChEr.NrO/file', '.izstore-backup', 'res', 'RES/help.txt'):
        wrap({'res/help.txt': b'changed', name: b'risky'})
        fetch(zip_rows('3'))
        run('raw-install', 'demo', code=1)
        assert (live / 'res/help.txt').read_bytes() == b'new help' and active.read_bytes() == nro
        clean()
    wrap({'save.dat': b'incoming', 'res/help.txt': b'new help',
          'prefs.cfg': b'new default', 'new.dat': b'new'})
    fetch(zip_rows('3'))
    assert 'Kept 1 existing file.' in run('install', 'demo')
    assert save.read_bytes() == b'user save'
    wrap({'res/help.txt': b'changed'})
    good = zip_rows('3')
    fetch(good.replace(sha(nro),'1'*64))
    run('raw-install','demo',code=1)
    fetch(good.replace(sha(archive.read_bytes()),'1'*64))
    run('raw-install','demo',code=1)
    assert active.read_bytes() == nro and (live / 'res/help.txt').read_bytes() == b'new help'
    with ZipFile(archive,'w') as z:
        z.writestr(member,nro)
        z.writestr('bundle/demo/res/help.txt',b'CRC fixture')
    archive.write_bytes(archive.read_bytes().replace(b'CRC fixture',b'bad fixture',1))
    fetch(zip_rows('3'))
    assert 'extraction failed' in run('raw-install','demo',code=1)
    assert (live / 'res/help.txt').read_bytes() == b'new help'
    clean()
    for kind in ('file','zip'):
        fields = good.splitlines()
        i = next(i for i, row in enumerate(fields) if row.startswith(kind+'\t'))
        values = fields[i].split('\t')
        for size in (0, 512*1024*1024, 512*1024*1024+1, 1363198599, 2**32-1, 2**32, 10**10):
            values[1] = str(size)
            fields[i] = '\t'.join(values)
            fetch('\n'.join(fields)+'\n', code=int(not 0 < size < 2**32))
    # Switching distribution format keeps the existing receipt and user data consistent.
    fetch(direct_rows('4',nro))
    assert run('updates').strip() == 'demo'
    run('install','demo')
    assert active.read_bytes() == nro and not (live / 'new.dat').exists()
    assert save.exists() and (live / 'prefs.cfg').read_text() == 'new default'
    wrap({'sub/data': b'asset'})
    fetch(zip_rows('5'))
    run('install','demo')
    assert (live / 'sub/data').read_bytes() == b'asset'
    run('remove','demo')
    assert not active.exists() and not (live / 'sub/data').exists() and save.exists()
    assert (live / 'prefs.cfg').read_text() == 'new default'
    clean()

    # Cheese 0.10.0 can rename a direct NRO without changing the app identity.
    sd = settings_dir.parents[1]
    named = sd / 'switch/demo/Custom Name.nro'
    fetch(direct_rows('6',nro))
    run('install','demo')
    custom = direct_rows('7',nro).replace('launcher.nro',named.name)
    fetch(custom.replace(named.name,'../escape.nro'),code=1)
    fetch(custom)
    assert run('updates').strip() == 'demo'
    named.parent.mkdir(parents=True,exist_ok=True)
    named.write_bytes(b'unmanaged')
    run('raw-install','demo',code=1)
    assert named.read_bytes()==b'unmanaged' and active.exists()
    named.unlink()
    run('install','demo')
    assert named.read_bytes()==nro and not active.exists() and not run('updates')
    wrap({'res/side.dat':b'local'})
    fetch(zip_rows('8').replace('launcher.nro',named.name))
    run('install','demo')
    assert (named.parent/'res/side.dat').read_bytes()==b'local'

    # Select only the Switch 2 subtree, retaining the publisher's SD layout.
    original = member
    member = 'nx2/switch/player/player-next.nro'
    target = sd / 'switch/player/player-next.nro'
    config = sd / 'player/settings.cfg'
    resource = sd / 'player/assets/theme'
    def multi(version, content, extra=None):
        with ZipFile(archive,'w',compression=ZIP_DEFLATED) as z:
            z.writestr('switch/player/player-next.nro',b'wrong platform')
            z.writestr(member,nro)
            z.writestr('nx2/switch/player/local.dat',content)
            z.writestr('nx2/player/settings.cfg',content)
            z.writestr('nx2/player/assets/theme',content)
            z.writestr('nx2/prepare-verified-copy.py',b'PC helper')
            if extra:
                z.writestr('nx2/'+extra,b'blocked')
        return zip_rows(version)

    # Unmodified IZSTORE4 rows are enough. Never accept extra catalog directives
    # or grant the archive access to unrelated SD folders.
    fetch(multi('9',b'old','Nintendo/other'))
    run('raw-install','demo',code=1)
    assert named.exists() and not target.exists() and not (sd/'Nintendo/other').exists()
    rows=multi('9',b'old')
    fetch(rows+'layout\tsd\tnx2\n',code=1)
    fetch(rows)
    outside=sd/'unrelated'
    outside.mkdir()
    config.parent.symlink_to(outside,target_is_directory=True)
    run('raw-install','demo',code=1)
    assert not list(outside.iterdir()) and named.exists()
    config.parent.unlink()
    run('install','demo')
    assert target.read_bytes()==nro and not named.exists() and not (named.parent/'res/side.dat').exists()
    assert resource.read_bytes()==b'old'
    assert not (sd/'prepare-verified-copy.py').exists()
    config.write_bytes(b'edited')
    fetch(multi('10',b'new','player/.izstore-launch-path'))
    run('raw-install','demo',code=1)
    assert resource.read_bytes()==b'old'
    fetch(multi('10',b'new'))
    run('install','demo')
    assert resource.read_bytes()==b'new' and config.read_bytes()==b'edited'
    target.unlink()
    assert run('updates').strip()=='demo'
    assert 'Restored 10' in run('install','demo')
    assert target.read_bytes()==nro and config.read_bytes()==b'edited'
    # The IZA edition must still show the installed NRO when an IZA is listed.
    alternative = (app('iza','99') + f'file\t{len(nro)}\t{sha(nro)}\tlauncher.iza\n'
                   + f'github\t{base}demo.iza\n')
    rows=zip_rows('10')
    for variants in (rows+alternative, alternative+rows):
        fetch(variants)
        selected=run('list').strip().split('\t')
        assert selected[1:] == ['1','10','10'], selected
    # Recover an interrupted SD-wide publish and then switch back to a legacy feed.
    (live/'.izstore-zip.apply').write_text('1+\t/player/assets/theme\n')
    resource.rename(live/'.izstore-z0.bak')
    resource.write_bytes(b'incomplete')
    run('list')
    assert resource.read_bytes()==b'new'
    fetch(direct_rows('11',nro))
    run('install','demo')
    assert active.exists() and not target.exists() and not resource.exists()
    assert config.read_bytes()==b'edited' and not (live/'.izstore-launch-path').exists()
    run('remove','demo')
    fetch(multi('12',b'again'))
    # A prior manual copy of a resource can coexist with the new installation.
    assert 'Kept 1 existing file.' in run('install','demo')
    assert config.read_bytes()==b'edited' and resource.read_bytes()==b'again'
    run('remove','demo')
    assert config.read_bytes()==b'edited' and not resource.exists()
    config.unlink()
    fetch(multi('12',b'again'))
    run('install','demo')
    run('remove','demo')
    assert not target.exists() and not resource.exists() and not config.exists()
    member=original
    clean()

    # Disabling the source leaves a removable local installation.
    wrap({'res/large.bin': bytes(256*1024)})
    fetch(zip_rows('16'))
    try:
        os.environ['IZ_STORE_TEST_FS_BYTES']='1'
        assert 'Not enough SD space' in run('raw-install','demo',code=1)
        os.environ['IZ_STORE_TEST_FS_BYTES']=str(archive.stat().st_size+512)
        assert 'Not enough SD space' in run('raw-install','demo',code=1)
        assert not active.exists() and not (live/'res/large.bin').exists()
    finally:
        del os.environ['IZ_STORE_TEST_FS_BYTES']
    run('install','demo')
    settings.write_text('IZCATALOGS3\nsd-off\n0\t'+url+'\n')
    os.environ['IZ_STORE_TEST_NO_DIR_SCAN']='1'
    try:
        assert not run('list') and run('installed').strip()=='demo'
        run('remove','demo')
    finally:
        del os.environ['IZ_STORE_TEST_NO_DIR_SCAN']
    assert not active.exists() and not run('installed') and save.exists()
    clean()

    # A flat executable can use its matching directory and adjacent data/.
    member='Switch/player.nro'
    flat=sd/'switch/player.nro'
    flat_map=sd/'switch/data/maps/Map With Spaces.map'
    with ZipFile(archive,'w') as z:
        z.writestr(member,nro)
        z.writestr('Switch/player/data/file',b'player')
        z.writestr('Switch/data/maps/Map With Spaces.map',b'map')
        z.writestr('INSTALL.txt',b'notes')
        z.writestr('prepare-verified-copy.py',b'PC helper')
    fetch(zip_rows('13'))
    run('install','demo')
    assert flat.read_bytes()==nro and (sd/'switch/player/data/file').read_bytes()==b'player'
    assert flat_map.read_bytes()==b'map'
    assert not (sd/'INSTALL.txt').exists()
    assert not (sd/'prepare-verified-copy.py').exists()
    run('remove','demo')
    assert not flat.exists() and not (sd/'switch/player/data/file').exists()
    assert not flat_map.exists()

    # Some writers use a 64-bit offset for a small NRO after large assets.
    # Lower the threshold to reproduce that layout on every test run.
    member='switch/player/player.nro'
    with patch('zipfile.ZIP64_LIMIT',len(nro)*2), ZipFile(archive,'w') as z:
        z.writestr('switch/player/disk.000',bytes(len(nro)))
        z.writestr('switch/player/disk.001',bytes(len(nro)))
        z.writestr(member,nro)
    fetch(zip_rows('12.1'))
    run('install','demo')
    assert (sd/'switch/player/player.nro').read_bytes()==nro
    run('remove','demo')
    clean()

    # NS2x releases include notices and preview images beside switch/.
    member='switch/player/player.nro'
    with ZipFile(archive,'w') as z:
        z.writestr(member,nro)
        z.writestr('licenses/freetype-FTL.txt',b'license')
        z.writestr('licenses/mesa.rst',b'notice')
        z.writestr('assets/GLideN64-LICENSE.txt',b'terms')
        z.writestr('assets/CHEATS-NOTICE.txt',b'terms')
        z.writestr('previews/main.png',b'preview')
    fetch(zip_rows('13'))
    run('install','demo')
    notice=live/'notices/licenses/freetype-FTL.txt'
    assert notice.read_bytes()==b'license'
    assert (live/'notices/assets/CHEATS-NOTICE.txt').read_bytes()==b'terms'
    assert not (sd/'previews/main.png').exists() and not (sd/'licenses/freetype-FTL.txt').exists()
    run('remove','demo')
    assert not notice.exists()
    for bad in ('licenses/extra.nro','assets/anything.bin','previews/tool.exe','switch/other/app.nro'):
        with ZipFile(archive,'w') as z:
            z.writestr(member,nro)
            z.writestr(bad,b'unrelated')
        fetch(zip_rows('13'))
        run('raw-install','demo',code=1)
        assert not (sd/bad).exists()
        clean()

    # Steamgrator-style SD subtree. A shorthand must never pick an arbitrary platform.
    member='sdcard/switch/player/player.nro'
    for wrapper in ('','Player-1.2/'):
        with ZipFile(archive,'w') as z:
            z.writestr(wrapper+member,nro)
            z.writestr(wrapper+'sdcard/player/wine/helper.nro',b'resource')
            z.writestr(wrapper+'pc/proxy.exe',b'pc')
            z.writestr(wrapper+'licenses/host.txt',b'host')
        fetch(zip_rows('13'))
        run('install','demo')
        assert (sd/'switch/player/player.nro').read_bytes()==nro
        assert (sd/'player/wine/helper.nro').read_bytes()==b'resource'
        assert not (sd/'pc/proxy.exe').exists() and not (live/'notices/licenses/host.txt').exists()
        run('remove','demo')
        assert not (sd/'player/wine/helper.nro').exists()
    with ZipFile(archive,'w') as z:
        for wrapper in ('one/','two/'): z.writestr(wrapper+member,nro)
    fetch(zip_rows('13'))
    assert 'Multiple sdcard' in run('raw-install','demo',code=1)
    assert not (sd/'switch/player/player.nro').exists()

    # Simulate a 0.9.x receipt. A switch/ path used to install beside the
    # receipt. An unchanged build stays installed and remains removable.
    member='switch/demo/demo.nro'
    with ZipFile(archive,'w') as z:
        z.writestr(member,nro)
    fetch(zip_rows('14'))
    active.write_bytes(nro)
    receipt=live/f'.izstore-{sha(nro)}.tsv'
    receipt.write_text('IZSTORE1\n'+zip_rows('14').split('github\t')[0].replace(
        'launcher.nro\n','launcher.nro\t1\n'))
    (live/'.izstore-resources.tsv').write_text('')
    assert run('list').strip().split('\t')[1]=='1' and not run('updates')
    with ZipFile(archive,'w') as z:
        z.writestr(member,exe2)
        z.writestr('switch/demo/data/new',b'new')
    fetch(zip_rows('15',exe2))
    run('install','demo')
    assert active.read_bytes()==exe2 and (live/'data/new').read_bytes()==b'new' and save.exists()
    run('remove','demo')
    assert not active.exists() and not receipt.exists()
    member=original
    clean()

    sample = Path(__file__).resolve().parents[1]/'docs/examples/sd-layout/catalog.tsv'
    source.write_bytes(sample.read_bytes())
    run('fetch-list',url)
    assert {line.split('\t')[0] for line in run('list').splitlines()} == {
        'sphaira','kodi','retroarch'}

    # Exercise offline installation with a real publisher archive when provided.
    external = os.environ.get('IZ_STORE_TEST_REAL_ZIP')
    if external:
        archive.write_bytes(Path(external).read_bytes())
        with ZipFile(archive) as z:
            member = os.environ.get('IZ_STORE_TEST_REAL_MEMBER')
            if not member:
                member, = [name for name in z.namelist() if name.lower().endswith('.nro')]
            executable = z.read(member)
        rows = zip_rows('6',executable).split('github\t',1)[0]
        payload = settings_dir / 'payloads' / 'demo' / sha(executable)
        payload.mkdir(parents=True,exist_ok=True)
        (payload / 'package.zip').write_bytes(archive.read_bytes())
        local.write_text('IZSTORE4\n' + rows)
        settings.write_text('IZCATALOGS3\nsd-on\n')
        existing_name = os.environ.get('IZ_STORE_TEST_REAL_EXISTING')
        existing = sd / existing_name if existing_name else None
        if existing:
            existing.parent.mkdir(parents=True,exist_ok=True)
            existing.write_bytes(b'pre-existing resource')
        result = run('install','demo')
        parts=Path(member).parts
        expected=sd.joinpath(*parts[parts.index('switch'):]) if 'switch' in parts else active
        assert expected.read_bytes() == executable
        run('remove','demo')
        if existing:
            assert 'Kept 1 existing file.' in result
            assert existing.read_bytes() == b'pre-existing resource'
        local.unlink()

    if standalone and os.environ.get('IZ_STORE_TEST_LARGE_ZIP'):
        member = 'demo.nro'
        chunk = bytes(1024*1024)
        with ZipFile(archive,'w',compression=ZIP_DEFLATED,compresslevel=1) as z:
            z.writestr(member,nro)
            with z.open('large.dat','w') as asset:
                for _ in range(1024):
                    asset.write(chunk)
        fetch(zip_rows('7'))
        run('install','demo')
        assert (live/'large.dat').stat().st_size == 1073741824
        run('remove','demo')
        assert not (live/'large.dat').exists()
        with ZipFile(archive,'w',compression=ZIP_DEFLATED,compresslevel=1) as z:
            z.writestr(member,nro)
            with z.open('oversize.dat','w') as asset:
                for _ in range(1024):
                    asset.write(chunk)
                asset.write(b'x')
        fetch(zip_rows('8'))
        run('install','demo')
        assert (live/'oversize.dat').stat().st_size == 1073741825
        run('remove','demo')
        assert not active.exists() and not (live/'oversize.dat').exists()
        clean()
        if os.environ['IZ_STORE_TEST_LARGE_ZIP']=='2':
            # Exercise a real >2 GiB archive, with the executable and central
            # directory past the signed 32-bit boundary. Needs 6+ GiB free.
            with ZipFile(archive,'w') as z:
                for name in ('root.000','root.001'):
                    with z.open(name,'w') as asset:
                        for _ in range(1024):
                            asset.write(chunk)
                z.writestr(member,nro)
            assert archive.stat().st_size > 2**31
            fetch(zip_rows('9'))
            run('install','demo')
            assert active.read_bytes()==nro
            for name in ('root.000','root.001'):
                assert (live/name).stat().st_size==2**30
            run('remove','demo')
            assert not any((live/name).exists() for name in ('root.000','root.001',member))
            clean()

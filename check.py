import hashlib
import json
import os
import runpy
from io import BytesIO
from pathlib import Path
import struct
import subprocess
import sys
import zlib
from tempfile import TemporaryDirectory
from PIL import Image

module = Path(__file__).resolve().parent
output = Path(sys.argv[1])
check_iza, check_nro = (value == '1' for value in sys.argv[2:])
descriptor = json.loads((module / 'module.json').read_text())
build_version = descriptor['moduleVersion']
version_label = f'Version {build_version}'.encode()

if check_iza:
    manifest = json.loads((module / 'switch/iza/app.json').read_text())
    assert manifest['version'] == build_version
    iza = (output / 'iz2s-cheese.iza').read_bytes()
    assert iza.startswith(b'IZSDAPP1')
    version, header_size, size, flags = struct.unpack_from('<4I', iza, 8)
    assert (version, header_size, size, flags) == (2, 512, len(iza), 1 | 1024)
    assert iza[24:72].rstrip(b'\0') == b'iz2s-cheese'
    assert iza[72:136].rstrip(b'\0').decode() == descriptor['name']
    assert iza[160:168] == bytes(8) and iza[368:400] == bytes(32)
    art_offset, art_size = struct.unpack_from('<2I', iza, 176 + 16)
    header, icons, compressed = struct.unpack_from('<8sII', iza, art_offset)
    assert header == b'IZSTOREB' and icons == 0 and 16 + compressed < art_size <= 0x100000-1024
    assert len(zlib.decompress(iza[art_offset+16:art_offset+16+compressed])) == 4*95*(1+60*63)
    offset, size = struct.unpack_from('<2I', iza, 176 + 16 * 10)
    assert offset >= 512 and size > 60000 and offset + size <= len(iza)
    native = iza[offset:offset + size]
    assert version_label in native
    assert b'sslConnectionDoHandshake' in native and b'swkbdShow' in native
    assert b'sb4IZ2SCheeseEvent' not in native and b'sb4NativeServicesVersion' not in native
    assert b'IZSTORE2\napp\t' not in iza

if check_nro:
    nro = (output / 'iz2s-cheese.nro').read_bytes()
    assert nro[16:20] == b'NRO0'
    mod = struct.unpack_from('<I', nro, 4)[0]
    assert nro[mod:mod+4] == b'MOD0' and b'OUN0\x02\0\0\0\x01\0\0\0' in nro[mod:mod+128]
    aset = struct.unpack_from('<I', nro, 24)[0]
    assert nro[aset:aset+4] == b'ASET'
    nacp_offset, nacp_size = struct.unpack_from('<2Q', nro, aset+24)
    nacp = nro[aset+nacp_offset:aset+nacp_offset+nacp_size]
    assert nacp[:0x200].split(b'\0', 1)[0].decode() == descriptor['name']
    assert nacp[0x3060:0x3070].rstrip(b'\0').decode() == build_version
    assert version_label in nro[:aset]
    fs, size = struct.unpack_from('<2Q', nro, aset+40)
    romfs = nro[aset+fs:aset+fs+size]
    assert size and b'font.bin' in romfs and b'brand.rgba' in romfs
    assert all(name not in romfs for name in (b'catalog.tsv', b'sources.json', b'payloads', b'IZSTORE2'))

with TemporaryDirectory(prefix='iz-store-check-') as directory:
    work = Path(directory)
    mock = work / 'catalog-download.c'
    mock.write_text(r'''
#include "download.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <errno.h>

/* Stop the process after a real SD rename, or emulate a failed media write
 * before the rename. The next invocation has no in-memory state to rely on. */
int __real_rename(const char *,const char *);
int __wrap_rename(const char *from,const char *to) {
    static bool fired;
    const char *leaf=strrchr(to,'/');
    const char *point=getenv("IZ_STORE_TEST_RENAME");
    if (fired || !point || strcmp(leaf ? leaf+1 : to,point)) return __real_rename(from,to);
    fired=true;
    if (getenv("IZ_STORE_TEST_ENOSPC")) { errno=ENOSPC; return -1; }
    int status=__real_rename(from,to);
    if (!status) _Exit(77);
    return status;
}

DIR *__real_opendir(const char *path);
DIR *__wrap_opendir(const char *path) {
    if (!getenv("IZ_STORE_TEST_NO_DIR_SCAN")) return __real_opendir(path);
    errno = ENOSYS;
    return NULL;
}

int __real_statvfs(const char *path, struct statvfs *result);
int __wrap_statvfs(const char *path, struct statvfs *result) {
    const char *available = getenv("IZ_STORE_TEST_FS_BYTES");
    if (!available) return __real_statvfs(path, result);
    memset(result, 0, sizeof *result);
    result->f_frsize = result->f_bsize = 1;
    result->f_bavail = strtoull(available, NULL, 10);
    return 0;
}

bool __wrap_catalog_download(const char *url, uint64_t limit, DownloadSink sink,
                             void *context, const atomic_bool *cancel, char out[DOWNLOAD_MESSAGE]) {
    if (cancel && atomic_load(cancel)) return false;
    FILE *requests = fopen(getenv("IZ_STORE_TEST_REQUESTS"), "a");
    if (!requests) return false;
    fprintf(requests, "%s\n", url);
    fclose(requests);
    const char *name = strrchr(url, '/');
    bool artwork = name && !strcmp(name, "/artwork.bin");
    const char *variable = strstr(url, "/second-feed/") ?
        (artwork ? "IZ_STORE_TEST_SECOND_ARTWORK" : "IZ_STORE_TEST_SECOND_CATALOG") :
        (artwork ? "IZ_STORE_TEST_ARTWORK_PACK" : "IZ_STORE_TEST_CATALOG");
    FILE *file = fopen(getenv(variable), "rb");
    if (!file) {
        snprintf(out, DOWNLOAD_MESSAGE, "Test source is offline.");
        return false;
    }
    unsigned char data[1024];
    size_t count;
    bool ok = true;
    while (ok && (count = fread(data, 1, sizeof data, file)) != 0) {
        ok = count <= limit && sink(context, data, count);
        limit -= ok ? count : 0;
    }
    ok = ok && !ferror(file);
    fclose(file);
    if (!ok) snprintf(out, DOWNLOAD_MESSAGE, "Test source read failed.");
    return ok;
}

bool __wrap_github_app_releases(const char *asset, unsigned page, DownloadSink sink, void *context,
                                const atomic_bool *cancel, char out[DOWNLOAD_MESSAGE]) {
    (void)asset;
    char path[1024];
    snprintf(path,sizeof path,"%s/page-%u.json",getenv("IZ_STORE_TEST_RELEASE"),page);
    FILE *file=fopen(path,"rb");
    if (!file) {
        snprintf(out,DOWNLOAD_MESSAGE,"No release data.");
        return false;
    }
    char data[1024];
    size_t count;
    bool ok=true;
    while (ok && (count=fread(data,1,sizeof data,file)))
        ok=(!cancel || !atomic_load(cancel)) && sink(context,data,count);
    fclose(file);
    return ok;
}

bool __wrap_github_download(const char *url, uint64_t size, DownloadSink sink, void *context,
                            const atomic_bool *cancel, char out[DOWNLOAD_MESSAGE]) {
    const char release[] = "https://github.com/test/fixtures/releases/download/";
    if (strncmp(url, release, sizeof release - 1) || !github_release_url(url, NULL)) return false;
    char path[1024];
    int length = snprintf(path, sizeof path, "%s/%s", getenv("IZ_STORE_TEST_RELEASE"),
                          strrchr(url,'/')+1);
    if (length < 0 || (size_t)length >= sizeof path) return false;
    FILE *file = fopen(path, "rb");
    if (!file) {
        snprintf(out, DOWNLOAD_MESSAGE, "Release file missing.");
        return false;
    }
    unsigned char data[1024];
    size_t count;
    bool ok = true;
    while (ok && (count = fread(data, 1, sizeof data, file)) != 0) {
        ok = (!cancel || !atomic_load(cancel)) && count <= size && sink(context, data, count);
        size -= ok ? count : 0;
    }
    ok = ok && !ferror(file) && size == 0;
    fclose(file);
    if (!ok) snprintf(out, DOWNLOAD_MESSAGE, "Release transfer failed.");
    return ok;
}
''')
    url = 'https://raw.githubusercontent.com/example/store-feed/main/catalog.tsv'
    community = 'https://raw.githubusercontent.com/dadadush/switch2-homebrew-catalog/main/catalog/catalog-v4.tsv'
    second_url = 'https://raw.githubusercontent.com/example/second-feed/main/catalog.tsv'
    source = work / 'feed.tsv'
    artwork = work / 'artwork.bin'
    second_source = work / 'second.tsv'
    second_artwork = work / 'second-artwork.bin'
    requests = work / 'requests.txt'
    external = os.environ.get('IZ_STORE_CHECK_CATALOG')
    initial = Path(external).read_text() if external else (
        'IZSTORE2\napp\tsample\tnro\t1.0\tSample app\tExample\tTools\tSample application.\n'
        'file\t123\t' + '0' * 64 + '\tlauncher.nro\n'
        'github\thttps://github.com/example/sample/releases/download/v1.0/sample.nro\n'
    )
    app_ids = [line.split('\t')[1] for line in initial.splitlines() if line.startswith('app\t')]
    assert app_ids
    image_pack = b'IZART1\n\x01' + app_ids[0].encode().ljust(48, b'\0') + b'\xff' * (96 * 96 * 4)
    release = work / 'release'
    release.mkdir()

    def digest(data):
        return hashlib.sha256(data).hexdigest()

    def file_row(data, name):
        return f'file\t{len(data)}\t{digest(data)}\t{name}\n'

    def online_iza(version, assets):
        header = bytearray(512)
        header[:8] = b'IZSDAPP1'
        struct.pack_into('<4I', header, 8, 2, len(header), len(header), 8 if assets else 0)
        header[24:32] = b'feed-iza'
        if assets:
            struct.pack_into('<2I', header, 160, len(assets), sum(map(len, assets.values())))
            identities = [[name, len(data), digest(data)] for name, data in sorted(assets.items())]
            binding = 'iz2s.sd-assets.v1\n' + json.dumps(identities, separators=(',', ':'))
            header[368:400] = hashlib.sha256(binding.encode()).digest()
        launcher = bytes(header)
        (release / 'program.iza').write_bytes(launcher)
        for name, data in assets.items():
            (release / name).write_bytes(data)
        return (f'app\tfeed-iza\tiza\t{version}\tFixture IZA\tExample\tTools\tTest.\n'
                + file_row(launcher, 'launcher.iza')
                + ''.join(file_row(data, name) for name, data in assets.items())
                + 'github\thttps://github.com/test/fixtures/releases/download/v1/program.iza\n')

    mixed_nro = ('IZSTORE2\napp\ttest-nro\tnro\t1.0\tFixture NRO\tExample\tTools\tTest.\n'
                 + file_row(b'nro', 'launcher.nro')
                 + 'github\thttps://github.com/test/fixtures/releases/download/v1/program.nro\n')
    for standalone in (False, True):
        binary = work / 'host-check'
        sd = work / ('sd-nro' if standalone else 'sd-iza')
        sd.mkdir()
        subprocess.run([
            os.environ.get('CC', 'cc'), '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
            f'-DIZ_STORE_VERSION="{build_version}"',
            *(['-DIZ_STORE_STANDALONE'] if standalone else []),
            '-I' + str(module / 'switch'), module / 'host-check.c', mock,
            *(module / 'switch' / name for name in ('store.c', 'ui.c', 'download.c', 'zip-reader.c', 'installed-artwork.c')),
            '-Wl,--wrap=catalog_download', '-Wl,--wrap=github_download', '-Wl,--wrap=github_app_releases', '-Wl,--wrap=statvfs', '-Wl,--wrap=opendir', '-Wl,--wrap=rename', '-lssl', '-lcrypto', '-o', binary,
        ], check=True)

        def run(*args, code=0):
            result = subprocess.run([binary, sd, *args], capture_output=True, text=True,
                                    env={**os.environ, 'IZ_STORE_TEST_CATALOG': str(source),
                                         'IZ_STORE_TEST_ARTWORK_PACK': str(artwork),
                                         'IZ_STORE_TEST_SECOND_CATALOG': str(second_source),
                                         'IZ_STORE_TEST_SECOND_ARTWORK': str(second_artwork),
                                         'IZ_STORE_TEST_REQUESTS': str(requests),
                                         'IZ_STORE_TEST_RELEASE': str(release)})
            assert result.returncode == code, (args, result.stdout, result.stderr)
            return result.stdout

        source.write_text(initial)
        artwork.write_bytes(image_pack)
        assert not run('list')
        assert not (sd / 'iz2s').exists()
        requests.write_text('')
        run('open-catalogs')
        assert requests.read_text().splitlines() == [community, community.rsplit('/',1)[0] + '/artwork.bin']
        assert [line.split('\t')[0] for line in run('list').splitlines()] == app_ids
        assert f'{len(app_ids)} online entries, 1 thumbnail.' in run('fetch-list', url)
        cache_key = digest(url.encode())
        cache = sd / f'iz2s/iz2s-cheese/catalog-{cache_key}.tsv'
        assert cache.read_text() == url + '\n' + initial
        assert [line.split('\t')[0] for line in run('list').splitlines()] == app_ids
        assert run('artwork').strip() == '1'
        artwork_cache = cache.with_name(f'artwork-{cache_key}.bin')
        assert artwork_cache.read_bytes() == url.encode() + b'\n' + image_pack
        artwork.write_bytes(image_pack[:-1])
        assert 'No new thumbnails' in run('fetch-list', url)
        assert artwork_cache.read_bytes() == url.encode() + b'\n' + image_pack
        assert run('artwork').strip() == '1'
        source.write_text('IZSTORE2\ninvalid\n')
        assert 'Line 2' in run('fetch-list', url, code=1)
        for ending in ('', '\r\n'):
            source.write_text('\ufeff' + initial.rstrip('\n').replace('\n','\r\n') + ending)
            run('fetch-list', url)
            assert len(run('list').splitlines()) == len(app_ids)
        source.write_text(initial)
        run('fetch-list',url)
        source.write_text(initial + 'x'*800)
        assert 'Row too long' in run('fetch-list',url,code=1)
        source.write_text(initial + '\x00')
        assert 'zero byte' in run('fetch-list',url,code=1)
        assert cache.read_text() == url + '\n' + initial
        assert len(run('list').splitlines()) == len(app_ids)
        assert 'enable a source' in run('fetch-list', '', code=1)
        assert not run('list')
        assert run('artwork').strip() == '0'
        (cache.parent / 'catalog.tsv').write_text(initial)
        (cache.parent / 'settings.txt').write_text('IZCATALOGS3\nsd-on\n')
        assert len(run('list').splitlines()) == len(app_ids)
        cache.unlink()
        artwork_cache.unlink()
        (cache.parent / 'settings.txt').write_text(url + '\n')
        source.write_text(initial)
        artwork.write_bytes(image_pack)
        assert '1 thumbnail.' in run('refresh')
        assert run('artwork').strip() == '1'
        artwork_cache.unlink()
        assert not run('load-catalog').strip()
        assert run('artwork').strip() == '1'

        # A normal startup must keep using cache. Y/Refresh must fetch both files,
        # even when a valid catalog and artwork are already cached.
        first_id = app_ids[0]
        updated_ids = [first_id, 'refresh-added']
        updated_feed = 'IZSTORE2\n' + ''.join(
            f'app\t{id}\tnro\t99.0\tUpdated app\tExample\tTools\tUpdated details.\n'
            'file\t123\t' + '0' * 64 + '\tlauncher.nro\n'
            'github\thttps://github.com/example/sample/releases/download/v99.0/sample.nro\n'
            for id in updated_ids)
        updated_art = b'IZART1\n\x02' + b''.join(
            id.encode().ljust(48, b'\0') + bytes([101 + i]) * (96 * 96 * 4)
            for i, id in enumerate(updated_ids))
        source.write_text(updated_feed)
        artwork.write_bytes(updated_art)
        requests.write_text('')
        assert not run('load-catalog').strip()
        assert requests.read_text() == ''
        assert cache.read_text() == url + '\n' + initial
        assert run('defer-refresh').splitlines() == ['Catalog updated. 2 online entries.', 'Before: 1', 'After: 2']
        assert requests.read_text().splitlines() == [url, url.rsplit('/', 1)[0] + '/artwork.bin']
        assert artwork_cache.read_bytes() == url.encode() + b'\n' + updated_art
        requests.write_text('')
        assert '2 online entries, 2 thumbnails.' in run('refresh')
        assert requests.read_text().splitlines() == [url, url.rsplit('/', 1)[0] + '/artwork.bin']
        assert cache.read_text() == url + '\n' + updated_feed
        assert artwork_cache.read_bytes() == url.encode() + b'\n' + updated_art
        refreshed = [line.split('\t') for line in run('list').splitlines()]
        assert [line[0] for line in refreshed] == updated_ids
        assert all(line[-1] == '99.0' for line in refreshed)

        source.write_text('IZSTORE2\ninvalid\n')
        assert 'showing cached catalog' in run('refresh', code=1)
        assert cache.read_text() == url + '\n' + updated_feed
        assert artwork_cache.read_bytes() == url.encode() + b'\n' + updated_art
        assert [line.split('\t')[0] for line in run('list').splitlines()] == updated_ids
        source.unlink()
        artwork.unlink()
        requests.write_text('')
        assert not run('load-catalog').strip()
        assert requests.read_text() == ''
        assert 'showing cached catalog' in run('refresh', code=1)
        assert 'Test source is offline' in run('refresh', code=1)
        assert [line.split('\t')[0] for line in run('list').splitlines()] == updated_ids
        assert run('artwork').strip() == '2'

        source.write_text(updated_feed)
        artwork.write_bytes(updated_art)
        second_ids = [first_id, 'second-only']
        second_feed = updated_feed.replace('refresh-added', 'second-only').replace('99.0', '98.0')
        # Older records from the same source belong to Versions, not Switch source.
        second_feed = second_feed.removeprefix('IZSTORE2\n')
        second_source.write_text('IZSTORE4\n' + second_feed.replace('98.0', '97.0') + second_feed)
        second_artwork.write_bytes(b'IZART1\n\x02' + b''.join(
            id.encode().ljust(48, b'\0') + b'\xa7' * (96 * 96 * 4) for id in second_ids))
        settings_file = cache.with_name('settings.txt')
        settings_file.write_text(f'IZCATALOGS1\nonline\n1\t{url}\n1\t{second_url}\n')
        requests.write_text('')
        assert '3 apps from 2/2 catalogs' in run('refresh')
        assert requests.read_text().splitlines() == [
            url, url.rsplit('/', 1)[0] + '/artwork.bin', second_url, second_url.rsplit('/', 1)[0] + '/artwork.bin']
        merged = [line.split('\t') for line in run('list').splitlines()]
        assert [(line[0], line[-1]) for line in merged] == [(first_id, '99.0'), ('refresh-added', '99.0'), ('second-only', '98.0')]
        assert run('artwork').strip() == '3'
        assert run('switch-source', first_id).strip() == '98.0'
        assert [r.split('\t')[0] for r in run('versions', first_id).splitlines()] == ['99.0', '98.0', '97.0']
        run('switch-source', 'second-only', code=3)
        settings_file.write_text(f'IZCATALOGS1\nonline\n1\t{second_url}\n1\t{url}\n')
        selected = next(line for line in run('list').splitlines() if line.startswith(first_id + '\t'))
        assert selected.endswith('\t99.0')
        assert run('switch-source', first_id).strip() == '98.0'
        settings_file.write_text(f'IZCATALOGS1\nonline\n1\t{url}\n1\t{second_url}\n')
        second_source.unlink()
        assert 'Available caches were kept' in run('refresh', code=1)
        assert 'second-only' in run('list')
        settings_file.write_text(f'IZCATALOGS1\nonline\n1\t{url}\n0\t{second_url}\n')
        requests.write_text('')
        assert '2 online entries' in run('refresh')
        assert second_url not in requests.read_text()
        assert 'second-only' not in run('list') and run('artwork').strip() == '2'
        settings_file.write_text(f'IZCATALOGS1\nonline\n0\t{url}\n0\t{second_url}\n')
        requests.write_text('')
        assert not run('refresh').strip()
        assert requests.read_text() == '' and not run('list')

        # A redirect is discovered at launch even with a valid cache.
        original_settings = f'IZCATALOGS1\nonline\n1\t{url}\n0\t{second_url}\n'
        settings_file.write_text(original_settings)
        for redirect, diagnostic in (
            (f'IZREDIRECT1\t{url}\n', 'redirect loop'),
            ('IZREDIRECT1\thttp://192.168.1.10/feed.tsv\n', 'same origin'),
            (f'IZREDIRECT1\t{second_url}\nextra\n', 'same origin'),
            (f'IZREDIRECT1\t{second_url}\n', 'Test source is offline'),
        ):
            source.write_text(redirect)
            assert diagnostic in run('open-catalogs', code=1)
            assert settings_file.read_text() == original_settings
            assert [line.split('\t')[0] for line in run('list').splitlines()] == updated_ids

        # Upgrade the old preset only after a successful check of the new URL.
        # An offline launch should still use the list cached under the old URL.
        former = community.replace('catalog-v4.tsv', 'catalog-new.tsv')
        old_settings = f'IZCATALOGS3\nsd-off\n3\t{former}\n0\t{second_url}\n'
        settings_file.write_text(old_settings)
        old_cache = settings_file.parent / ('catalog-' + digest(former.encode()) + '.tsv')
        old_cache.write_text(former + '\n' + initial)
        settings_file.with_name('catalog-' + digest(community.encode()) + '.tsv').unlink()
        source.unlink()
        requests.write_text('')
        assert 'showing cached catalog' in run('open-catalogs', code=1)
        assert requests.read_text().splitlines() == [community]
        assert settings_file.read_text() == old_settings
        assert [line.split('\t')[0] for line in run('list').splitlines()] == app_ids
        source.write_text(updated_feed.replace('IZSTORE2', 'IZSTORE4'))
        for legacy_config in (old_settings, f'IZCATALOGS1\nonline\n1\t{former}\n0\t{second_url}\n',
                              f'IZCATALOGS3\nsd-off\n1\t{former}\n0\t{second_url}\n'):
            settings_file.write_text(legacy_config)
            requests.write_text('')
            assert 'Catalog address updated' in run('open-catalogs')
            assert requests.read_text().splitlines()[0] == community
            assert settings_file.read_text() == old_settings.replace(former, community)
        settings_file.write_text(f'IZCATALOGS3\nsd-off\n2\t{former}\n')
        requests.write_text('')
        run('open-catalogs')
        assert not requests.read_text()
        settings_file.write_text(f'IZCATALOGS3\nsd-off\n2\t{former}\n1\t{community}\n')
        requests.write_text('')
        run('open-catalogs')
        assert requests.read_text().splitlines() == [community]
        assert settings_file.read_text() == f'IZCATALOGS3\nsd-off\n3\t{community}\n'
        source.write_text(f'IZREDIRECT1\t{second_url}\n')
        settings_file.write_text(f'IZCATALOGS1\nonline\n1\t{community}\n0\t{second_url}\n')
        second_source.write_text(updated_feed.replace('refresh-added', 'second-only'))
        requests.write_text('')
        assert 'Catalog address updated' in run('open-catalogs')
        assert requests.read_text().splitlines()[:2] == [community, second_url]
        assert settings_file.read_text() == f'IZCATALOGS3\nsd-off\n3\t{second_url}\n'
        assert 'second-only' in run('list') and 'refresh-added' not in run('list')
        requests.write_text('')
        run('open-catalogs')
        assert requests.read_text().splitlines()[0] == second_url and community not in requests.read_text()
        source.write_text(updated_feed)
        settings_file.write_text(f'IZCATALOGS1\nonline\n1\t{url}\n0\t{second_url}\n')

        active = sd / ('switch/iz2s-cheese/catalog' if standalone else 'iz2s/modules/iz2s-cheese/catalog')
        active.mkdir(parents=True)
        local_id = 'sd-fixture'
        local = ('IZSTORE2\napp\tsd-fixture\tnro\t1.0\tSD App\tExample\tTools\tTest.\n'
                 'file\t123\t' + '0' * 64 + '\tlauncher.nro\n')
        (active / 'catalog.tsv').write_text(local)
        (active / 'artwork.bin').write_bytes(b'IZART1\n\x01' + local_id.encode().ljust(48, b'\0') + b'\xfe' * (96 * 96 * 4))
        assert local_id not in run('list')
        settings_file.write_text(f'IZCATALOGS2\nsd\n1\t{url}\n0\t{second_url}\n')
        assert [line.split('\t')[0] for line in run('list').splitlines()] == [local_id]
        assert run('artwork').strip() == '1'
        requests.write_text('')
        assert 'SD catalog reloaded' in run('refresh')
        assert requests.read_text() == ''
        assert [line.split('\t')[0] for line in run('list').splitlines()] == [local_id]
        settings_file.write_text(f'IZCATALOGS3\nsd-on\n1\t{url}\n0\t{second_url}\n')
        assert '3 apps from 2/2 catalogs' in run('refresh')
        assert [line.split('\t')[0] for line in run('list').splitlines()] == [*updated_ids, local_id]
        assert run('artwork').strip() == '3'
        (active / 'catalog.tsv').write_text('invalid\n')
        assert 'SD catalog. Line 1' in run('refresh', code=1)
        assert [line.split('\t')[0] for line in run('list').splitlines()] == updated_ids
        (active / 'catalog.tsv').write_text(local)
        settings_file.write_text(f'IZCATALOGS3\nsd-on\n0\t{url}\n0\t{second_url}\n')
        install_root = sd / ('switch' if standalone else 'iz2s/modules')
        jpeg = BytesIO()
        Image.new('RGB', (32, 32), (255, 0, 0)).save(jpeg, format='JPEG')
        image = jpeg.getvalue()
        nro = bytearray(32 + 56)
        nro[16:20] = b'NRO0'
        struct.pack_into('<I', nro, 24, 32)
        struct.pack_into('<4sIQQ', nro, 32, b'ASET', 0, 56, len(image))
        artwork_nro = work / 'image with spaces.nro'
        artwork_nro.write_bytes(nro + image)
        generated = work / 'generated-artwork.bin'
        generator = [sys.executable, module / 'tools/build-artwork.py', generated, f'{local_id}={artwork_nro}']
        for extra, header in (([], b'IZART2\n\x01\x00\x00\x00'), (['--legacy'], b'IZART1\n\x01')):
            subprocess.run([*generator, *extra], check=True)
            packed = generated.read_bytes()
            assert packed.startswith(header + local_id.encode().ljust(48, b'\x00'))
            assert len(packed) == len(header) + 48 + 96 * 96 * 4 and packed[-1] == 255
        rejected = subprocess.run([*generator, generator[-1]], capture_output=True, text=True)
        assert rejected.returncode == 2 and 'duplicate app ID' in rejected.stderr
        assert generated.read_bytes() == packed
        for id in (local_id, 'not-in-catalog'):
            binary_path = install_root / id / (id+'.nro' if standalone else 'launcher.nro')
            binary_path.parent.mkdir()
            binary_path.write_bytes(nro + image)
        assert run('installed').splitlines() == [local_id]
        icon = int(run('icon', local_id), 16)
        assert icon >> 24 == 255 and icon & 255 >= 250
        (install_root / local_id / '.izcheese-icon.rgba').write_bytes(b'\x00\xff\x00\xff' * (96 * 96))
        assert run('icon', local_id).strip() == 'ff00ff00'
        assert not run('updates')

        # Exercise the actual install path on both editions with a valid Switch 2 NRO.
        payload = bytearray(4096)
        struct.pack_into('<I', payload, 4, 128)
        payload[16:20] = b'NRO0'
        payload[128:132] = b'MOD0'
        struct.pack_into('<4sII', payload, 156, b'OUN0', 2, 1)

        def numbered_feed(version, build):
            payload[-1] = build
            (release / 'program.nro').write_bytes(payload)
            source.write_text(f'IZSTORE2\napp\ttest-nro\tnro\t{version}\tTest\tExample\tTools\tTest.\n'
                              + file_row(payload, 'launcher.nro')
                              + 'github\thttps://github.com/test/fixtures/releases/download/v1/program.nro\n')
            run('fetch-list', url)

        numbered_feed('v1.9', 1)
        assert 'Installed v1.9' in run('install', 'test-nro')
        numbered_feed('1.10.0', 2)
        assert run('updates').strip() == 'test-nro'
        assert 'Updated to 1.10.0' in run('install', 'test-nro')
        nro_path = install_root / 'test-nro' / ('test-nro.nro' if standalone else 'launcher.nro')
        installed_bytes = nro_path.read_bytes()
        numbered_feed('v1.9', 1)
        assert not run('updates') and run('installed').strip() == 'test-nro'
        assert 'newer version' in run('raw-install', 'test-nro', code=1)
        run('install', 'test-nro', code=3)
        assert nro_path.read_bytes() == installed_bytes
        for version, build in [('1.10', 3), ('1-beta', 4), ('0.2-beta', 5)]:
            numbered_feed(version, build)
            assert run('updates').strip() == 'test-nro'
            assert run('install', 'test-nro').strip() == 'Installed ' + version
            assert not run('updates') and nro_path.read_bytes() == payload
        assert 'Removed' in run('remove', 'test-nro')

        runpy.run_path(str(module / 'tests/app_versions.py'))['verify'](
            run, source, release, url, bytes(payload), install_root, standalone)

        runpy.run_path(str(module / 'tests/zip_install_cases.py'))['verify'](
            run, source, release, url, bytes(payload), install_root, standalone, cache.parent)

        source.write_text(mixed_nro + online_iza('1.0', {}))
        artwork.write_bytes(image_pack)
        assert '2 online entries' in run('fetch-list', url)
        assert [line.split('\t')[0] for line in run('list').splitlines()] == ['test-nro', 'feed-iza']
        if standalone:
            assert not run('raw-install', 'feed-iza', code=2)
            assert not (install_root / 'feed-iza').exists()
            continue
        assert 'Installed 1.0' in run('raw-install', 'feed-iza')
        app_dir = install_root / 'feed-iza'
        launcher = app_dir / 'launcher.iza'
        old_launcher = launcher.read_bytes()

        resources = {f'asset-{digest(data)}.izdata': data for data in (b'first file', b'second file')}
        resources = dict(sorted(resources.items(), reverse=True))
        updated = mixed_nro + online_iza('2.0', resources)
        source.write_text(updated)
        assert '2 online entries' in run('fetch-list', url)

        last = next(reversed(resources))
        (release / last).write_bytes(b'X' * len(resources[last]))
        assert 'SHA-256' in run('raw-install', 'feed-iza', code=1)
        assert launcher.read_bytes() == old_launcher
        assert not list(app_dir.glob('*.izdata'))
        (release / last).write_bytes(resources[last])

        wrong_data = b'Y' * len(resources[last])
        wrong_name = f'asset-{digest(wrong_data)}.izdata'
        source.write_text(updated.replace(file_row(resources[last], last), file_row(wrong_data, wrong_name)))
        assert '2 online entries' in run('fetch-list', url)
        assert 'incompatible' in run('raw-install', 'feed-iza', code=1)
        assert launcher.read_bytes() == old_launcher

        source.write_text(updated)
        assert '2 online entries' in run('fetch-list', url)
        assert 'Updated to 2.0' in run('raw-install', 'feed-iza')
        assert launcher.read_bytes() == (release / 'program.iza').read_bytes()
        assert all((app_dir / name).read_bytes() == data for name, data in resources.items())
        (app_dir / last).unlink()
        assert run('updates').strip() == 'feed-iza'
        assert 'Restored 2.0' in run('install', 'feed-iza')
        assert (app_dir / last).read_bytes() == resources[last] and not run('updates')
        assert 'Removed' in run('raw-remove', 'feed-iza')
        assert not launcher.exists() and not list(app_dir.glob('*.izdata'))


print('Verified catalog migration, redirects, thumbnails, version selection, NRO/ZIP rollback, IZA rollback, direct NRO priority and ZIP resource install/update/rollback/removal in both editions.')

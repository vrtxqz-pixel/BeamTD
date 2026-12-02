#!/usr/bin/env python3
"""Rebuild the v4.2 APK with the first-person shim, HUD, and weapon assets, then sign it
(JAR v1 + APK Signature Scheme v2) with the key in first-person/.signing/ (created on first
use, never committed).

Usage: package_apk.py <original.apk> <native-build-dir> <assets-dir> <out.apk> [package]
Every file under <assets-dir> replaces or adds assets/<same path> in the APK, and every file
under first-person/res/ (the Breakdown launcher icons, tools/make_brand.py) replaces res/<same
name>. The manifest package becomes [package] (default com.breakdown.zylxdev) and the launcher
label LABEL; the native build must be made with the same PACKAGE so the engine's files folder
matches."""
import base64, datetime, hashlib, io, os, struct, sys, zipfile
from pathlib import Path

import patch_picker_dex  # tools/, beside this script
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa
from cryptography.hazmat.primitives.serialization import pkcs7
from cryptography.x509.oid import NameOID

HERE = Path(__file__).resolve().parent.parent
orig_apk, native, assets, out_apk = sys.argv[1:5]
package = sys.argv[5] if len(sys.argv) > 5 else 'com.breakdown.zylxdev'
OLD_PACKAGE = 'com.reteardown.xaview'
OLD_LABEL, LABEL = 'Teardown Mobile', 'Breakdown'
sys.path.insert(0, str(Path(__file__).resolve().parent))
from rename_package import add_permission, list_permissions, rename_manifest_package  # noqa: E402

# ---- replacement set -------------------------------------------------------
repl = {}
for abi in ('arm64-v8a', 'armeabi-v7a', 'x86', 'x86_64'):
    for name in ('libTeardownPerfTest_Recompile.so', 'libTeardownCore.so'):
        repl['lib/%s/%s' % (abi, name)] = Path(native, 'lib', abi, name).read_bytes()
for p in sorted(Path(assets).rglob('*')):
    if p.is_file():
        repl['assets/' + p.relative_to(assets).as_posix()] = p.read_bytes()
for p in sorted((HERE / 'res').glob('*')):
    if p.is_file():
        repl['res/' + p.name] = p.read_bytes()

# ---- key -------------------------------------------------------------------
sdir = HERE / '.signing'
sdir.mkdir(exist_ok=True)
kp, cp = sdir / 'key.pem', sdir / 'cert.der'
if not kp.exists():
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'Breakdown First Person')])
    now = datetime.datetime(2026, 1, 1)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
            .serial_number(x509.random_serial_number()).not_valid_before(now)
            .not_valid_after(now + datetime.timedelta(days=365 * 30)).sign(key, hashes.SHA256()))
    kp.write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                     serialization.NoEncryption()))
    os.chmod(kp, 0o600)
    cp.write_bytes(cert.public_bytes(serialization.Encoding.DER))
key = serialization.load_pem_private_key(kp.read_bytes(), password=None)
cert = x509.load_der_x509_certificate(cp.read_bytes())
certder = cert.public_bytes(serialization.Encoding.DER)

# ---- entries ---------------------------------------------------------------
# The v4.2 .bin map importer, replaced by map mods (assets/ui/mods.lua); v83's driving HUD artwork,
# replaced by BeamNG's apps in v84 (a base made from a Breakdown APK still carries it); Russian Town,
# bundled until v84 (v85 ships the BeamNG maps only; already-installed copies stay on the phone).
REMOVED = {'assets/ui/map_import.lua', 'assets/mods/russian-town-winter.tdmod'} | {'assets/ui/fp/drive/%s.png' % n for n in (
    'abs', 'brake_warn', 'camera', 'chev_left', 'chev_right', 'disc', 'engine', 'exit', 'fire', 'gauge',
    'handbrake', 'horn', 'ring', 'strip', 'wheel')}
entries = []  # (name, data, compress)


def package_paths(name, data):
    """Scripts fall back to /data/data/<package>/files (the engine leaves game.logpath empty);
    ours write the original package there, and the folder must name the new one."""
    if not (name.startswith('assets/') and name.endswith('.lua') and package):
        return data
    old_dir = ('/data/data/%s/files' % OLD_PACKAGE).encode()
    if old_dir in data:
        data = data.replace(old_dir, ('/data/data/%s/files' % package).encode())
        print('%s: %s -> /data/data/%s/files' % (name, old_dir.decode(), package))
    assert OLD_PACKAGE.encode() not in data, '%s still names %s' % (name, OLD_PACKAGE)
    return data


with zipfile.ZipFile(orig_apk) as z:
    seen = set()
    for info in z.infolist():
        if info.filename.startswith('META-INF/'):
            continue
        if info.filename in REMOVED:
            print('removed:', info.filename)
            continue
        data = repl.get(info.filename, None)
        if data is None:
            data = z.read(info.filename)
        if info.filename == 'AndroidManifest.xml' and package:
            data = rename_manifest_package(data, OLD_PACKAGE, package)
        if info.filename == 'AndroidManifest.xml':
            # The launcher label is a plain string in the manifest's pool, like the package.
            data = rename_manifest_package(data, OLD_LABEL, LABEL)
            print('label:', OLD_LABEL, '->', LABEL)
        if info.filename == 'classes.dex':
            # The v4.2 picker bridge copied only *.bin up to 32 MiB (tools/patch_picker_dex.py).
            data, changed = patch_picker_dex.patch(data)
            print('classes.dex: picker copy (any file, 512 MiB cap, progress, cancel)',
                  'patched' if changed else 'already patched')
        if info.filename == 'AndroidManifest.xml':
            # Multiplayer needs sockets.
            data = add_permission(data, 'android.permission.INTERNET')
            print('permissions:', ', '.join(list_permissions(data)))
        entries.append((info.filename, package_paths(info.filename, data), info.compress_type))
        seen.add(info.filename)
    for name in sorted(repl):
        if name not in seen:
            entries.append((name, package_paths(name, repl[name]), zipfile.ZIP_STORED if name.endswith('.png') else zipfile.ZIP_DEFLATED))


def b64(b): return base64.b64encode(b).decode()


def mf_section(lines):
    out = b''
    for line in lines:
        raw = line.encode()
        out += raw[:70] + b'\r\n'
        raw = raw[70:]
        while raw:
            out += b' ' + raw[:69] + b'\r\n'
            raw = raw[69:]
    return out + b'\r\n'


mf_head = mf_section(['Manifest-Version: 1.0', 'Created-By: 1.0 (ReTeardown first-person)'])
sections = [(n, mf_section(['Name: ' + n, 'SHA-256-Digest: ' + b64(hashlib.sha256(d).digest())])) for n, d, _ in entries]
mf = mf_head + b''.join(s for _, s in sections)
sf = mf_section(['Signature-Version: 1.0', 'Created-By: 1.0 (Android)',
                 'SHA-256-Digest-Manifest: ' + b64(hashlib.sha256(mf).digest()), 'X-Android-APK-Signed: 2'])
sf += b''.join(mf_section(['Name: ' + n, 'SHA-256-Digest: ' + b64(hashlib.sha256(s).digest())]) for n, s in sections)
rsa_blob = pkcs7.PKCS7SignatureBuilder().set_data(sf).add_signer(cert, key, hashes.SHA256()).sign(
    serialization.Encoding.DER, [pkcs7.PKCS7Options.DetachedSignature,
                                 pkcs7.PKCS7Options.NoAttributes])
meta = [('META-INF/MANIFEST.MF', mf), ('META-INF/FIRSTPERSON.SF', sf), ('META-INF/FIRSTPERSON.RSA', rsa_blob)]

# ---- unsigned (v1-signed) zip with 4-byte aligned stored entries -----------
buf = io.BytesIO()
with zipfile.ZipFile(buf, 'w') as zf:
    for name, data, comp in [(n, d, zipfile.ZIP_DEFLATED) for n, d in meta] + entries:
        zi = zipfile.ZipInfo(name, date_time=(2026, 11, 14, 0, 0, 0))
        zi.compress_type = comp
        zi.external_attr = 0o644 << 16
        if comp == zipfile.ZIP_STORED:
            pos = buf.tell() + 30 + len(name.encode()) + 6
            pad = (-pos) % 4
            zi.extra = struct.pack('<HHH', 0xD935, 2 + pad, 4) + b'\0' * pad
        zf.writestr(zi, data, compress_type=comp, compresslevel=9 if comp == zipfile.ZIP_DEFLATED else None)
apk = buf.getvalue()

# ---- APK Signature Scheme v2 -----------------------------------------------
eocd = apk.rindex(b'PK\x05\x06')
cd_off = struct.unpack_from('<I', apk, eocd + 16)[0]


def chunked(parts):
    digests = []
    for part in parts:
        for i in range(0, len(part), 1 << 20):
            c = part[i:i + (1 << 20)]
            digests.append(hashlib.sha256(b'\xa5' + struct.pack('<I', len(c)) + c).digest())
    return hashlib.sha256(b'\x5a' + struct.pack('<I', len(digests)) + b''.join(digests)).digest()


def lp(b): return struct.pack('<I', len(b)) + b


ALG = 0x0103  # RSASSA-PKCS1-v1_5 with SHA2-256
digest = chunked([apk[:cd_off], apk[cd_off:eocd], apk[eocd:]])
signed = lp(lp(struct.pack('<I', ALG) + lp(digest))) + lp(lp(certder)) + lp(b'')
sig = key.sign(signed, padding.PKCS1v15(), hashes.SHA256())
pub = key.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
signer = lp(signed) + lp(lp(struct.pack('<I', ALG) + lp(sig))) + lp(pub)
value = lp(lp(signer))
pair = struct.pack('<Q', 4 + len(value)) + struct.pack('<I', 0x7109871A) + value
size = len(pair) + 8 + 16
block = struct.pack('<Q', size) + pair + struct.pack('<Q', size) + b'APK Sig Block 42'
new_eocd = bytearray(apk[eocd:])
struct.pack_into('<I', new_eocd, 16, cd_off + len(block))
final = apk[:cd_off] + block + apk[cd_off:eocd] + bytes(new_eocd)
Path(out_apk).write_bytes(final)
print('%s: %d bytes, sha256 %s, cert sha256 %s' % (out_apk, len(final), hashlib.sha256(final).hexdigest(),
                                                   hashlib.sha256(certder).hexdigest()))

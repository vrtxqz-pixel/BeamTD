#!/usr/bin/env python3
"""BeamNG.drive's own sounds, read from its FMOD Studio banks, for the soft-body converter
(tools/beam_convert.py): the engine's rpm bands, the starter, the crash and glass one-shots.

    beam_audio.py <gameengine.zip | folder> list [prefix]     sample names
    beam_audio.py <...> bands <sampleName>                    an engine's bands (I4_2_engine, V8_cross_exhaust)
    beam_audio.py <...> event <event>                         the samples an event can play
    beam_audio.py <...> wav <name> <out.wav>                  one sample, mono

The archive (or a folder with the same tree) holds art/sound/fmod/desktop/*.bank and
art/sound/blends/*.sfxBlend2D.json. A bank is a RIFF file whose chunks name each other by 16 byte
GUIDs; this reads what the sounds need, as the 0.21 banks have it (found in the data, not FMOD's code):
  main_preload.strings.bank    event path -> event GUID (a radix trie of path pieces)
  vehicle.bank, vehicle_preload.bank
      an event lists parameter sheets (PMLB: the modules laid along an rpm, load... axis) and a
      timeline (TLNB). A module is one sample (WAIT), a playlist (MUIT, SPIT) or another event (EVIT).
      A band's crossfades are volume curves (CTRL -> CURV) over rpm; its INST holds its trim and the
      rpm it plays at its own pitch.
  vehicle.assets.bank, vehicle_preload.assets.bank
      WAVS (wave GUID -> FSB chunk, sample) and the FSB5 chunks: Vorbis, PCM16 and FADPCM audio.
A jbeam sound name (I4_2_engine) names a blend file whose eventName is the engine's FMOD event.

Needs numpy; the fsb5 package (pip install fsb5: FMOD strips the headers off its Vorbis streams and
fsb5 puts them back, through libvorbis and libogg); ffmpeg with libvorbis (it decodes the Vorbis and
encodes encode_ogg's files). The output is build data from the player's own copy of the game."""
import argparse, bisect, collections, json, mmap, os, re, shutil, struct, subprocess, wave, zipfile
from functools import cached_property

import numpy as np

DESKTOP = 'art/sound/fmod/desktop/'
BANKS = ('vehicle', 'vehicle_preload')  # events in <name>.bank, their audio in <name>.assets.bank
MODULE_LISTS = (b'EVTS', b'TLNS', b'PMLS', b'WAIS', b'MUIS', b'SPIS', b'EVIS')
Sample = collections.namedtuple('Sample', 'name rate channels frames start end vorbis')
Index = collections.namedtuple('Index', 'modules ctrl curves waves')
VORBIS, PCM16, FADPCM = 15, 2, 16  # FSB5 codecs
FSB_RATES = {1: 8000, 2: 11000, 3: 11025, 4: 16000, 5: 22050, 6: 24000, 7: 32000, 8: 44100, 9: 48000}
BAND = re.compile(r'^.*?_(eng|exh)(?:_rear)?_(open|muff.ed)_\d+[a-z]?_(on|off)(?:_\w+)?$')  # "muffIed": a typo in the I6's names


# ---- files and RIFF ---------------------------------------------------------------------------
def _map(path):
    with open(path, 'rb') as f:
        return mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)


class _Files:
    """The archive's (or folder's) files as memoryviews, by their archive path, ignoring case."""

    def __init__(self, path):
        self.path, self.maps = path, {}
        self.zf = zipfile.ZipFile(path) if os.path.isfile(path) else None
        if self.zf:
            self.names = {n.lower(): n for n in self.zf.namelist()}
        else:
            walk = os.walk(os.path.join(path, 'art', 'sound'))
            rel = (os.path.relpath(os.path.join(d, f), path).replace(os.sep, '/') for d, _, fs in walk for f in fs)
            self.names = {r.lower(): r for r in rel}

    def find(self, name):
        return self.names.get(name.lower())

    def open(self, name):
        rel = self.find(name)
        if rel is None:
            raise FileNotFoundError('%s is not in %s' % (name, self.path))
        info = self.zf.getinfo(rel) if self.zf else None
        if info and info.compress_type != zipfile.ZIP_STORED:
            return memoryview(self.zf.read(info))
        key = '' if info else rel  # one map for the archive, one per file in a folder
        if key not in self.maps:
            self.maps[key] = _map(self.path if info else os.path.join(self.path, rel))
        whole = memoryview(self.maps[key])
        if not info:
            return whole
        n, k = struct.unpack_from('<HH', whole, info.header_offset + 26)  # the banks are stored: read in place
        start = info.header_offset + 30 + n + k
        return whole[start:start + info.file_size]


def _riff(buf, a, b):
    """(tag, start, end) of the RIFF chunks in buf[a:b]; a LIST's items follow its 4 byte type."""
    while a + 8 <= b:
        tag, n = struct.unpack_from('<4sI', buf, a)
        yield tag, a + 8, a + 8 + n
        a += 8 + n + (n & 1)


def _project(buf):
    """(tag, start, end) of the chunks of a bank's LIST PROJ."""
    for tag, a, b in _riff(buf, 12, len(buf)):
        if tag == b'LIST' and buf[a:a + 4] == b'PROJ':
            return _riff(buf, a + 4, b)
    return iter(())


def _lists(buf, wanted):
    """(list type, start, end) of the project's lists of the wanted types; items follow the type."""
    for tag, a, b in _project(buf):
        if tag == b'LIST' and bytes(buf[a:a + 4]) in wanted:
            yield bytes(buf[a:a + 4]), a + 4, b


def _varint(buf, p):
    w, = struct.unpack_from('<H', buf, p)
    if w & 0x8000:
        return (w & 0x7FFF) | struct.unpack_from('<H', buf, p + 2)[0] << 15, p + 4
    return w, p + 2


def _read_strings(buf):
    """{lower case path: GUID} of a strings bank. Its STDT chunk is a radix trie: 8 byte nodes (24 bit
    offset of the node's piece in a NUL separated pool, 24 bit first child or GUID index, child count),
    then the GUIDs, then the pool; counts are shifted left once, and bit 0 says a record size follows."""
    stdt = next(bytes(buf[a:b]) for tag, a, b in _project(buf) if tag == b'STDT')
    count, p = _varint(stdt, 4)
    p += 2 * (count & 1)
    nodes = [struct.unpack_from('<2I', stdt, p + 8 * i) for i in range(count >> 1)]
    p += 8 * len(nodes)
    count, p = _varint(stdt, p)
    p += 2 * (count & 1)
    guids = [stdt[p + 16 * i:p + 16 * i + 16] for i in range(count >> 1)]
    p += 16 * len(guids)
    size, p = _varint(stdt, p)
    pool, out = stdt[p:p + size], {}

    def walk(i, path):
        w0, w1 = nodes[i]
        s = w0 & 0xFFFFFF
        if s < len(pool):  # the root and the leaves have no piece
            path += pool[s:pool.index(b'\0', s)].decode('utf-8', 'replace')
        if w1 >> 24:
            for c in range(w1 & 0xFFFFFF, (w1 & 0xFFFFFF) + (w1 >> 24)):
                walk(c, path)
        else:
            out[path.lower()] = guids[w1 & 0xFFFFFF]
    walk(0, '')
    return out


def _read_modules(buf):
    """An event bank's modules by GUID: ({guid: (list type, scan, buf, start, end)}, {CTRL guid: curve
    guid}, {curve guid: (buf, start, end)}). scan is the chunk that names other modules (a playlist's
    PLST, else the first chunk); start and end span the module's chunks."""
    items, ctrl, curves = {}, {}, {}
    for _, a, b in _lists(buf, MODULE_LISTS + (b'CTRS', b'CRVS')):
        for tag, x, y in _riff(buf, a, b):
            if tag == b'CTRL':
                ctrl[bytes(buf[x:x + 16])] = bytes(buf[x + 32:x + 48])
            elif tag == b'CURV':
                curves[bytes(buf[x:x + 16])] = (buf, x, y)
            elif tag == b'LIST':
                chunks = list(_riff(buf, x + 4, y))
                scan = next((c for c in chunks if c[0] == b'PLST'), chunks[0])
                guid = bytes(buf[chunks[0][1]:chunks[0][1] + 16])
                items[guid] = (bytes(buf[x:x + 4]), bytes(buf[scan[1]:scan[2]]), buf, x + 4, y)
    return items, ctrl, curves


def _knots(buf, a, b):
    """The (x, y) knots of a CURV chunk: GUID, owner GUID, shifted count, element size, 16 byte knots."""
    n = struct.unpack_from('<H', buf, a + 32)[0] >> 1
    return [struct.unpack_from('<2f', buf, a + 36 + 16 * i) for i in range(n)]


# ---- audio ------------------------------------------------------------------------------------
class _Fsb:
    """One FSB5 chunk: its sample table, from the header alone (the audio is sliced per sample)."""

    def __init__(self, buf):
        magic, version, n, head_size, name_size, data_size, self.mode = struct.unpack_from('<4s6I', buf)
        if magic != b'FSB5':
            raise ValueError('not an FSB5 chunk')
        p = 60 if version else 64
        tab = bytes(buf[p:p + head_size + name_size])
        self.buf, self.base, self.samples = buf, p + head_size + name_size, []
        q, rows = 0, []
        for _ in range(n):  # 64 bit sample headers: more-flag, rate code, channels - 1, offset / 16, frames
            raw, = struct.unpack_from('<Q', tab, q)
            q += 8
            more, rate, channels = raw & 1, FSB_RATES.get(raw >> 1 & 15), (raw >> 5 & 1) + 1
            start, frames, meta = (raw >> 6 & 0xFFFFFFF) * 16, raw >> 34, {}
            while more:  # extra chunks: more-flag, size, type (1 channels, 2 rate, 11 the Vorbis setup CRC)
                w, = struct.unpack_from('<I', tab, q)
                more, size = w & 1, w >> 1 & 0xFFFFFF
                meta[w >> 25] = tab[q + 4:q + 4 + size]
                q += 4 + size
            rate = struct.unpack('<I', meta[2])[0] if 2 in meta else rate
            rows.append((rate, meta[1][0] if 1 in meta else channels, frames, start, meta.get(11)))
        cuts = sorted({r[3] for r in rows})  # a sample's audio ends where the next one starts
        for i, (rate, channels, frames, start, vorbis) in enumerate(rows):
            end = cuts[bisect.bisect_right(cuts, start)] if start < cuts[-1] else data_size
            name = '%04d' % i
            if name_size:
                s = head_size + struct.unpack_from('<I', tab, head_size + 4 * i)[0]
                name = tab[s:tab.index(b'\0', s)].decode('utf-8', 'replace')
            vorbis = vorbis and (struct.unpack_from('<I', vorbis)[0], vorbis[4:])
            self.samples.append(Sample(name, rate, channels, frames, start, end, vorbis))

    def data(self, s):
        return bytes(self.buf[self.base + s.start:self.base + s.end])


def _fadpcm(data, channels, frames):
    """FMOD's FADPCM -> int16 (frames, channels). A 140 byte frame holds 256 samples: 8 blocks of 32
    with a 4 bit coefficient pair and shift each, two history samples, and the 4 bit residuals. Every
    frame restarts from its own history, so the frames decode side by side. Channels are interleaved
    by frame (the banks hold only mono, so that is untested)."""
    fr = np.frombuffer(data, np.uint8)[:len(data) // 140 * 140].reshape(-1, 140)
    head = np.ascontiguousarray(fr[:, :12])
    coefs, shifts = head[:, :8].view('<u4').T
    h1, h2 = head[:, 8:].view('<i2').T.astype(np.int32)
    nib = np.arange(0, 32, 4, dtype=np.uint32)
    words = np.ascontiguousarray(fr[:, 12:]).view('<u4')
    shift = np.repeat(22 - ((shifts[:, None] >> nib) & 15).astype(np.int32), 4, axis=1)[:, :, None]
    x = ((words[:, :, None] >> nib & 15) << 28).view(np.int32) >> shift
    x = np.ascontiguousarray(x.reshape(len(fr), 256).T)
    table = np.array([(0, 0), (60, 0), (122, 60), (115, 52), (98, 55), (0, 0), (0, 0)], np.int32)
    pair = table[((coefs[:, None] >> nib) & 15) % 7]
    c1, c2 = (np.ascontiguousarray(np.repeat(pair[:, :, i], 32, axis=1).T) for i in (0, 1))
    out = np.empty((256, len(fr)), np.int16)
    for k in range(256):
        h1, h2 = np.clip((x[k] - h2 * c2[k] + h1 * c1[k]) >> 6, -32768, 32767), h1
        out[k] = h1
    return out.T.reshape(-1, channels, 256).transpose(0, 2, 1).reshape(-1, channels)[:frames]


def _ffmpeg(args, data):
    exe = shutil.which('ffmpeg')
    if not exe:
        raise RuntimeError('ffmpeg is not installed (it decodes the Vorbis audio and encodes the Ogg files)')
    p = subprocess.run([exe, '-v', 'error', '-nostdin'] + args, input=data, capture_output=True)
    err = p.stderr.decode('utf-8', 'replace').strip()
    if p.returncode:
        raise RuntimeError('this ffmpeg has no libvorbis encoder' if 'libvorbis' in err else 'ffmpeg failed: ' + err)
    return p.stdout


def encode_ogg(pcm, rate, out_rate=32000, quality=3):
    """Mono 16 bit pcm at rate -> an Ogg Vorbis file (bytes) at out_rate, by ffmpeg's libvorbis."""
    pcm = np.asarray(pcm)
    if pcm.dtype != np.int16:
        pcm = np.clip(np.rint(pcm), -32768, 32767)
    return _ffmpeg(['-f', 's16le', '-ar', str(int(rate)), '-ac', '1', '-i', 'pipe:0', '-ar', str(int(out_rate)),
                    '-c:a', 'libvorbis', '-q:a', str(quality), '-fflags', '+bitexact', '-flags:a', '+bitexact', '-f', 'ogg', 'pipe:1'],
                   pcm.astype('<i2').tobytes())


# ---- the sounds -------------------------------------------------------------------------------
class AudioSource:
    """BeamNG's vehicle audio. path is gameengine.zip or a folder with the same tree; banks load when
    first needed, into caches that are not filled thread-safely (the converter uses one thread)."""

    def __init__(self, path):
        self.files = _Files(path)

    @cached_property
    def _paths(self):
        return _read_strings(self.files.open(DESKTOP + 'main_preload.strings.bank'))

    @cached_property
    def _ix(self):
        """Both event banks' modules and curves, and {wave GUID: (bank, FSB chunk, sample)}."""
        items, ctrl, curves, waves = {}, {}, {}, {}
        for bank in BANKS:
            for have, found in zip((items, ctrl, curves), _read_modules(self.files.open('%s%s.bank' % (DESKTOP, bank)))):
                have.update(found)
            buf = self.files.open('%s%s.assets.bank' % (DESKTOP, bank))
            for _, a, b in _lists(buf, (b'WAVS',)):
                for tag, x, _ in _riff(buf, a, b):
                    if tag == b'WAV ':
                        flags, packed = struct.unpack_from('<2I', buf, x + 16)
                        waves[bytes(buf[x:x + 16])] = (bank, flags >> 16, packed >> 16)
        return Index(items, ctrl, curves, waves)

    @cached_property
    def _fsbs(self):
        """{(bank, chunk): _Fsb} of the audio banks."""
        fsbs = {}
        for bank in BANKS:
            buf = self.files.open('%s%s.assets.bank' % (DESKTOP, bank))
            snd = [(a, b) for tag, a, b in _riff(buf, 12, len(buf)) if tag == b'SND ']
            for chunk, (a, b) in enumerate(snd):
                a += bytes(buf[a:a + 64]).find(b'FSB5')  # FMOD pads the FSB5 to its alignment
                fsbs[bank, chunk] = _Fsb(buf[a:b])
        return fsbs

    @cached_property
    def _by_name(self):
        """{sample name: (_Fsb, Sample)}, the first of equal names."""
        out = {}
        for fsb in self._fsbs.values():
            for s in fsb.samples:
                out.setdefault(s.name, (fsb, s))
        return out

    def names(self, prefix=''):
        """Sorted names of the samples (no extension) in the vehicle banks that start with prefix."""
        return sorted(n for n in self._by_name if n.startswith(prefix))

    def pcm(self, name):
        """A sample as (int16 mono numpy array, sample rate); stereo is averaged."""
        if name not in self._by_name:
            raise KeyError('no sample named %r' % name)
        fsb, s = self._by_name[name]
        data = fsb.data(s)
        if fsb.mode == VORBIS:
            try:
                import fsb5.vorbis
            except (ImportError, OSError) as e:
                raise RuntimeError('decoding the Vorbis samples needs the fsb5 package with libvorbis and libogg (pip install fsb5): %s' % e)
            meta = {fsb5.MetadataChunkType.VORBISDATA: fsb5.VorbisData(*s.vorbis)}
            ogg = fsb5.vorbis.rebuild(fsb5.Sample(s.name, s.rate, s.channels, s.start, s.frames, meta, data))
            x = np.frombuffer(_ffmpeg(['-i', 'pipe:0', '-f', 's16le', 'pipe:1'], bytes(ogg)), '<i2')
            x = x[:len(x) // s.channels * s.channels].reshape(-1, s.channels)[:s.frames]
        elif fsb.mode == PCM16:
            x = np.frombuffer(data, '<i2')[:s.frames * s.channels].reshape(-1, s.channels)
        elif fsb.mode == FADPCM:
            x = _fadpcm(data, s.channels, s.frames)
        else:
            raise NotImplementedError('%s is FSB5 codec %d' % (name, fsb.mode))
        mono = x[:, 0] if s.channels == 1 else np.rint(x.mean(axis=1, dtype=np.float64))
        return mono.astype(np.int16), s.rate

    def _event(self, event):
        """The GUID of an event path; BeamNG writes event:>A>B, FMOD event:/A/B."""
        return self._paths.get(event.replace('>', '/').lower())

    def _reach(self, guid):
        """(the sample modules, the wave GUIDs) an event can play: its parameter sheets and timeline
        name modules, and a playlist or event module names more. The names are plain 16 byte GUIDs."""
        modules, waves = self._ix.modules, self._ix.waves
        seen, todo, samples, found = {guid}, [guid], [], set()
        while todo:
            scan = modules[todo.pop()][1]
            for o in range(len(scan) - 15):
                g = scan[o:o + 16]
                if g in waves:
                    found.add(g)
                elif g in modules and g not in seen:
                    seen.add(g)
                    todo.append(g)
                    if modules[g][0] == b'WAIT':
                        samples.append(g)
        return samples, found

    def _sample_of(self, wave_guid):
        bank, chunk, index = self._ix.waves[wave_guid]
        return self._fsbs[bank, chunk].samples[index].name

    def event_samples(self, event):
        """The samples an FMOD event can play (event:>A>B>C as BeamNG names it, or event:/A/B/C), sorted;
        [] if the event is unknown."""
        guid = self._event(event)
        if guid not in self._ix.modules:
            return []
        return sorted({self._sample_of(g) for g in self._reach(guid)[1]})

    def engine_bands(self, sound_name):
        """The rpm bands of an engine sound (a jbeam soundConfig sampleName: I4_2_engine), by (ref_rpm,
        name): dicts with name (the sample), layer 'eng' or 'exh', variant 'muffled' (intake muffled) or
        'open', load 'on' or 'off', ref_rpm (the rpm the sample plays at its own pitch), fade_in (rpm_a,
        rpm_b) and fade_out (rpm_c, rpm_d) (the band's volume ramps 0 -> 1 and 1 -> 0 over these rpm;
        None at the ends of the range) and trim_db. [] if the sound is unknown or isn't made of rpm
        bands (the electric motor, the old looped engines)."""
        event, blend = sound_name, self.files.find('art/sound/blends/%s.sfxBlend2D.json' % sound_name)
        if blend:
            event = json.loads(bytes(self.files.open(blend)).decode('utf-8-sig')).get('eventName') or ''
        guid = self._event(event)
        ix = self._ix
        if guid not in ix.modules:
            return []
        bands = []
        for g in self._reach(guid)[0]:
            buf, a, b = ix.modules[g][2:]
            part = {tag: (x, y) for tag, x, y in _riff(buf, a, b)}
            name = self._sample_of(bytes(buf[part[b'WAIB'][0] + 16:part[b'WAIB'][0] + 32]))
            m = BAND.match(name)
            if not m:
                continue
            inst = part[b'INST'][0]
            band = {'name': name, 'layer': m[1], 'variant': 'open' if m[2] == 'open' else 'muffled', 'load': m[3],
                    'ref_rpm': struct.unpack_from('<f', buf, inst + 72)[0], 'fade_in': None, 'fade_out': None,
                    'trim_db': round(struct.unpack_from('<f', buf, inst + 16)[0], 2)}
            for tag, x, y in _riff(buf, part[b'LIST'][0] + 4, part[b'LIST'][1]):  # PRPS: the properties
                for o in range(x, y - 15):
                    curve = ix.curves.get(ix.ctrl.get(bytes(buf[o:o + 16])))
                    knots = _knots(*curve) if curve else ()
                    if len(knots) == 2:
                        band['fade_in' if knots[1][1] > knots[0][1] else 'fade_out'] = (knots[0][0], knots[1][0])
            bands.append(band)
        return sorted(bands, key=lambda b: (b['ref_rpm'], b['name']))


# ---- command line -----------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser(description="BeamNG's vehicle audio, from its FMOD banks")
    ap.add_argument('source', help='gameengine.zip, or a folder holding the same art/ tree')
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('list').add_argument('prefix', nargs='?', default='')
    sub.add_parser('bands').add_argument('sound')
    sub.add_parser('event').add_argument('event')
    w = sub.add_parser('wav')
    w.add_argument('name')
    w.add_argument('out')
    a = ap.parse_args()
    src = AudioSource(a.source)
    if a.cmd == 'list':
        print('\n'.join(src.names(a.prefix)))
    elif a.cmd == 'bands':
        bands = src.engine_bands(a.sound)
        if not bands:
            raise SystemExit('%s: unknown, or not made of rpm bands' % a.sound)

        def ramp(r):
            return ' '.join('%.1f' % v for v in r) if r else '-'
        print('%-30s %-3s %-7s %-4s %9s %6s  %-20s %-20s' % ('name', 'lyr', 'variant', 'load', 'ref_rpm', 'trim', 'fade_in', 'fade_out'))
        for b in bands:
            print('%-30s %-3s %-7s %-4s %9.1f %6.2f  %-20s %-20s' % (b['name'], b['layer'], b['variant'], b['load'], b['ref_rpm'],
                                                                     b['trim_db'], ramp(b['fade_in']), ramp(b['fade_out'])))
    elif a.cmd == 'event':
        names = src.event_samples(a.event)
        if not names:
            raise SystemExit('%s: unknown, or plays no samples' % a.event)
        print('\n'.join(names))
    else:
        try:
            pcm, rate = src.pcm(a.name)
        except KeyError as e:
            raise SystemExit(e.args[0])
        with wave.open(a.out, 'wb') as f:
            f.setnchannels(1)
            f.setsampwidth(2)
            f.setframerate(rate)
            f.writeframes(pcm.astype('<i2').tobytes())
        print('%s: %d samples, %d Hz, %.2f s' % (a.out, len(pcm), rate, len(pcm) / rate))


if __name__ == '__main__':
    main()

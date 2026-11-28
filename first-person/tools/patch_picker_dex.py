#!/usr/bin/env python3
"""Rewrites the v4.2 picker bridge's MapCopyTask.run for 50-512 MB Workshop ZIPs.

The v4.2 bridge (classes.dex, built by the skill's build_picker_dex.py) copied
only *.bin files up to 32 MiB. The new run():

  * accepts any file name (the game decides what the file is);
  * deletes stale files/map_picker.cancel and files/map_picker.progress;
  * learns the size via ContentResolver.openFileDescriptor(uri, "r")
    .getStatSize() (closed again; -1, 0 or any failure = unknown, never fatal);
  * fails early when the size is over 512 MiB or getFilesDir().getUsableSpace()
    is below size + 64 MiB (64 MiB when the size is unknown);
  * writes files/map_picker.progress = "<copied> <total or -1>\\n" (atomically,
    through MapPickerBridge.write) before the first chunk, every 1 MiB and at
    the end, and at every 1 MiB checks files/map_picker.cancel (deleted, then
    fails with "Cancelled");
  * still stops at 512 MiB copied, and keeps the v4.2 status protocol, tmp
    file, rename, error path and runOnUiThread unchanged.

Failures go through the old handler, so map_picker.status is
"error\\n" + Exception.toString(), e.g. "error\\njava.io.IOException: Cancelled".

The DEX is re-indexed and rebuilt by tools/picker_dex.py; every other method
keeps its instructions (only the id operands change).

    python3 tools/patch_picker_dex.py in.dex out.dex
"""
import sys

import picker_dex

BR = 'Lcom/reteardown/xaview/MapPickerBridge;'
CP = 'Lcom/reteardown/xaview/MapCopyTask;'
PA = 'Lcom/reteardown/xaview/MapPickerActivity;'
A = 'Landroid/app/Activity;'
ST = 'Ljava/lang/String;'
F = 'Ljava/io/File;'
URI = 'Landroid/net/Uri;'
CR = 'Landroid/content/ContentResolver;'
PFD = 'Landroid/os/ParcelFileDescriptor;'
IN = 'Ljava/io/InputStream;'
OUT = 'Ljava/io/FileOutputStream;'
IOE = 'Ljava/io/IOException;'
CLOSE = 'Ljava/io/Closeable;'
RUN = 'Ljava/lang/Runnable;'

V42_MARK = 'Choose a compiled .bin map; VOX/XML/ZIP conversion is not supported.'
DONE_MARK = 'map_picker.progress'
CAP = 512 << 20
CAP_MSG = 'The file is larger than 512 MB.'
MARGIN = 64 << 20
STEP = 1 << 20

M_WRITE = (BR, 'write', 'V', (A, ST, ST))
M_DELETE = (BR, 'delete', 'V', (A, ST))
M_CLOSE = (BR, 'close', 'V', (CLOSE,))
M_PROGRESS = (CP, 'progress', 'V', (A, 'I', 'J'))
M_CONCAT = (ST, 'concat', ST, (ST,))
M_FILE = (F, '<init>', 'V', (F, ST))


def throw(c, msg):
    """new IOException(msg) in v0/v1, as the v4.2 builder's throw()."""
    return (c.new(0, IOE).string(1, msg).call('direct', (IOE, '<init>', 'V', (ST,)), (0, 1))
            .throw_reg(0))


def concat(c, a, b):
    return c.call('virtual', M_CONCAT, (a, b)).result(a, obj=True)


def progress_code():
    """static progress(Activity a, int copied, long total): v4=a v5=copied v6:v7=total."""
    c = picker_dex.Asm(8, 4)
    c.call('static', (ST, 'valueOf', ST, ('I',)), (5,)).result(0, obj=True)
    c.string(1, ' ')
    concat(c, 0, 1)
    c.call('static', (ST, 'valueOf', ST, ('J',)), (6, 7)).result(1, obj=True)
    concat(c, 0, 1)
    c.string(1, '\n')
    concat(c, 0, 1)
    c.string(1, 'map_picker.progress').call('static', M_WRITE, (4, 1, 0))
    return c.ret().code()


def run_code():
    # v0-v3 temps (throw() uses v0/v1, the handler v0-v3); v4:v5 size (long, -1 =
    # unknown); v6 filesDir; v7 buffer; v8 read count; v9 copied (int); v10 in;
    # v11 out; v12 activity; v13 uri, then the tmp File; v14 display name;
    # v15 this, then size-known flag, then next progress mark, then the bin File.
    c = picker_dex.Asm(16, 1)
    c.const(10, 0).const(11, 0)
    c.get(12, 15, (CP, 'activity', PA)).get(13, 15, (CP, 'uri', URI))
    c.label('start')
    c.string(1, 'map_picker.cancel').call('static', M_DELETE, (12, 1))
    c.string(1, 'map_picker.progress').call('static', M_DELETE, (12, 1))
    c.string(1, 'map_picker.status').string(2, 'copying').call('static', M_WRITE, (12, 1, 2))
    c.call('direct', (CP, 'displayName', ST, ()), (15,)).result(14, obj=True)
    c.call('virtual', (A, 'getFilesDir', F, ()), (12,)).result(6, obj=True)
    c.const_wide(4, -1)
    # Size probe: its own try block (handler 'probed_error') so a failure only
    # leaves the size unknown. Try blocks may not nest, so 'start' is split.
    c.label('probe')
    c.call('virtual', (A, 'getContentResolver', CR, ()), (12,)).result(0, obj=True)
    c.string(1, 'r')
    c.call('virtual', (CR, 'openFileDescriptor', PFD, (URI, ST)), (0, 13, 1)).result(0, obj=True)
    c.cond('eqz', 0, 'probe_end')
    c.call('virtual', (PFD, 'getStatSize', 'J', ()), (0,)).result(4, wide=True)
    c.call('virtual', (PFD, 'close', 'V', ()), (0,))
    c.label('probe_end')
    c.go('probed')
    c.label('probe_error').move_exception(0)
    c.label('probed')
    c.const_wide(0, 0).cmp_long(15, 4, 0)
    c.cond('gtz', 15, 'sized')
    c.const_wide(4, -1).const(15, -1)
    c.label('sized')
    c.cond('ltz', 15, 'cap_ok')
    c.const_wide(0, CAP).cmp_long(8, 4, 0)
    c.cond('lez', 8, 'cap_ok')
    throw(c, CAP_MSG)
    c.label('cap_ok')
    c.const_wide(2, MARGIN)
    c.cond('ltz', 15, 'need')
    c.binop2(0xbb, 2, 4)  # add-long/2addr v2, v4
    c.label('need')
    c.call('virtual', (F, 'getUsableSpace', 'J', ()), (6,)).result(0, wide=True)
    c.cmp_long(8, 0, 2)
    c.cond('gez', 8, 'space_ok')
    c.const(8, 20).binop2(0xc4, 0, 8)  # shr-long/2addr: free MB, rounded down
    c.call('static', (ST, 'valueOf', ST, ('J',)), (0, 1)).result(7, obj=True)
    c.string(9, 'Not enough free space: ')
    c.cond('ltz', 15, 'free_msg')
    c.const_wide(0, STEP - 1).binop2(0xbb, 2, 0).binop2(0xc4, 2, 8)  # needed MB, rounded up
    c.call('static', (ST, 'valueOf', ST, ('J',)), (2, 3)).result(0, obj=True)
    c.string(1, 'the file needs ')
    concat(c, 9, 1)
    concat(c, 9, 0)
    c.string(1, ' MB, ')
    concat(c, 9, 1)
    c.label('free_msg')
    concat(c, 9, 7)
    c.string(1, ' MB are free.')
    concat(c, 9, 1)
    c.new(0, IOE).call('direct', (IOE, '<init>', 'V', (ST,)), (0, 9)).throw_reg(0)
    c.label('space_ok')
    c.call('virtual', (A, 'getContentResolver', CR, ()), (12,)).result(0, obj=True)
    c.call('virtual', (CR, 'openInputStream', IN, (URI,)), (0, 13)).result(10, obj=True)
    c.cond('nez', 10, 'stream_ok')
    throw(c, 'The selected provider did not return a readable file.')
    c.label('stream_ok')
    c.new(13, F).string(1, 'map_picker_input.tmp').call('direct', M_FILE, (13, 6, 1))
    c.new(8, OUT).call('direct', (OUT, '<init>', 'V', (F,)), (8, 13)).mv(11, 8, obj=True)
    c.const(0, 65536).new_array(7, 0, '[B')
    c.const(9, 0)
    c.call('static', M_PROGRESS, (12, 9, 4, 5))
    c.const(15, STEP)
    c.label('loop')
    c.call('virtual', (IN, 'read', 'I', ('[B',)), (10, 7)).result(8)
    c.cond('ltz', 8, 'eof')
    c.cond('eqz', 8, 'loop')
    c.binop2(0xb0, 9, 8)  # add-int/2addr v9, v8
    c.const(0, CAP)
    c.cond('le', 9, 'bounded', 0)
    throw(c, CAP_MSG)
    c.label('bounded')
    c.const(0, 0).call('virtual', (OUT, 'write', 'V', ('[B', 'I', 'I')), (11, 7, 0, 8))
    c.cond('lt', 9, 'loop', 15)
    # One step per 64 KiB read keeps the mark ahead of the copied count.
    c.const(0, STEP).binop2(0xb0, 15, 0)
    c.call('static', M_PROGRESS, (12, 9, 4, 5))
    c.new(0, F).string(1, 'map_picker.cancel').call('direct', M_FILE, (0, 6, 1))
    c.call('virtual', (F, 'exists', 'Z', ()), (0,)).result(1)
    c.cond('eqz', 1, 'loop')
    c.call('virtual', (F, 'delete', 'Z', ()), (0,))
    throw(c, 'Cancelled')
    c.label('eof')
    c.const(0, 8)
    c.cond('ge', 9, 'size_ok', 0)
    throw(c, 'The selected file is empty or too small.')
    c.label('size_ok')
    c.call('static', M_CLOSE, (10,)).const(10, 0)
    c.call('static', M_CLOSE, (11,)).const(11, 0)
    c.call('static', M_PROGRESS, (12, 9, 4, 5))
    c.new(15, F).string(1, 'map_picker_input.bin').call('direct', M_FILE, (15, 6, 1))
    c.call('virtual', (F, 'renameTo', 'Z', (F,)), (13, 15)).result(0)
    c.cond('nez', 0, 'published')
    throw(c, 'Could not save the selected map into private app storage.')
    c.label('published')
    c.string(1, 'map_picker.status').string(2, 'ready\n')
    concat(c, 2, 14)
    c.call('static', M_WRITE, (12, 1, 2))
    c.label('stop')
    c.go('finish')
    # v4.2 error path, unchanged.
    c.label('error').move_exception(0)
    c.call('virtual', ('Ljava/lang/Exception;', 'toString', ST, ()), (0,)).result(3, obj=True)
    c.call('static', M_CLOSE, (10,))
    c.call('static', M_CLOSE, (11,))
    c.string(1, 'map_picker_input.tmp').call('static', M_DELETE, (12, 1))
    c.string(2, 'error\n')
    concat(c, 2, 3)
    c.string(1, 'map_picker.status').call('static', M_WRITE, (12, 1, 2))
    c.label('finish')
    c.call('virtual', (A, 'runOnUiThread', 'V', (RUN,)), (12, 12))
    c.ret()
    c.catch('start', 'probe', 'error')
    c.catch('probe', 'probe_end', 'probe_error')
    c.catch('probe_end', 'stop', 'error')
    return c.code()


def patch(dex):
    """Returns (new DEX bytes, True), or (dex, False) if it is already patched."""
    d = picker_dex.parse(dex)
    if DONE_MARK in d.strings:
        return bytes(dex), False
    if V42_MARK not in d.strings:
        raise ValueError('this DEX has no v4.2 picker bridge')
    run = d.code(CP, 'run')
    if run != (CP, 'run', 'V', ()):
        raise ValueError('unexpected MapCopyTask.run: %r' % (run,))
    for m in (M_WRITE, M_DELETE, M_CLOSE):
        if m not in d.codes:
            raise ValueError('bridge helper %s.%s missing' % m[:2])
    d.codes[run] = run_code()
    d.codes[M_PROGRESS] = progress_code()
    d.cls(CP)['direct'].append((M_PROGRESS, 0x0a))  # private static
    return picker_dex.build(d), True


if __name__ == '__main__':
    src, dst = sys.argv[1:3]
    out, changed = patch(open(src, 'rb').read())
    open(dst, 'wb').write(out)
    print('picker bridge: large-file copy %s' % ('added' if changed else 'already present'))

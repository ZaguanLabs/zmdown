"""Compare structured and plain layouts over the complete CommonMark corpus."""
import ctypes
import json
import locale
from pathlib import Path
root = Path(__file__).resolve().parents[1]
locale.setlocale(locale.LC_ALL, '')
lib = ctypes.CDLL(str(root / '.build/conformance.so'))
libc = ctypes.CDLL(None)
libc.free.argtypes = [ctypes.c_void_p]
class Options(ctypes.Structure):
    _fields_ = [('width', ctypes.c_uint), ('color', ctypes.c_int),
                ('gfm', ctypes.c_int), ('links', ctypes.c_int)]
class Document(ctypes.Structure):
    _fields_ = [('pairs', ctypes.POINTER(ctypes.c_char_p)), ('count', ctypes.c_size_t)]
lib.zmd_render_document.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(Options),
                                   ctypes.POINTER(ctypes.POINTER(Document)), ctypes.POINTER(ctypes.c_char_p)]
lib.zmd_document_free.argtypes = [ctypes.POINTER(Document)]
lib.zmd_render.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(Options),
                          ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_size_t), ctypes.POINTER(ctypes.c_char_p)]
count = 0
for example in json.loads((root / 'tests/fixtures/commonmark-0.31.2.json').read_text()):
    text = example['markdown'].encode()
    for width in (1, 7, 20, 80):
        plain, size, error = ctypes.c_void_p(), ctypes.c_size_t(), ctypes.c_char_p()
        options = Options(width, 0, 0, 1)
        rc = lib.zmd_render(text, len(text), ctypes.byref(options), ctypes.byref(plain), ctypes.byref(size), ctypes.byref(error))
        doc = ctypes.POINTER(Document)()
        options.color = 1  # Structured output must remain free of ANSI regardless.
        structured_rc = lib.zmd_render_document(text, len(text), ctypes.byref(options), ctypes.byref(doc), ctypes.byref(error))
        try:
            assert structured_rc == rc, (example['example'], width, error.value)
            if rc:
                assert not doc
                continue
            result = doc.contents
            d = {result.pairs[i*2].decode(): result.pairs[i*2+1].decode() for i in range(result.count)}
            assert len(d) == result.count
            rows = []
            for i in range(1, int(d['line_count'])+1):
                key = f'line,{i}'
                spans = [f'{key},span,{j}' for j in range(1, int(d[key+',span_count'])+1)]
                row = d[key+',text']
                assert row == ''.join(d[s+',text'] for s in spans)
                assert int(d[key+',cells']) == sum(int(d[s+',cells']) for s in spans)
                assert int(d[key+',cells']) <= width
                assert int(d[key+',block']) <= int(d['block_count'])
                assert all(int(d[s+',style']) & ~127 == 0 for s in spans)
                assert not any(ord(c)<32 for c in row)
                rows.append(row+'\n')
            assert ''.join(rows).encode() == ctypes.string_at(plain, size.value), (example['example'], width)
            count += 1
        finally:
            libc.free(plain)
            lib.zmd_document_free(doc)
print(f'CommonMark structured output: {count} successful layouts reconstruct plain output exactly')

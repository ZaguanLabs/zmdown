"""Run the Unicode 17 extended grapheme boundary corpus against the C core."""
import ctypes
import hashlib
from pathlib import Path
root = Path(__file__).resolve().parents[1]
for entry in (root / 'vendor/unicode/SHA256SUMS').read_text().splitlines():
    digest, name = entry.split()
    assert hashlib.sha256((root / 'vendor/unicode' / name).read_bytes()).hexdigest() == digest, name
lib = ctypes.CDLL(str(root / '.build/conformance.so'))
class State(ctypes.Structure):
    _fields_ = [(name, ctypes.c_uint) for name in
                ('previous', 'have_previous', 'regional', 'indic', 'emoji')]
lib.zmd_grapheme_break.argtypes = [ctypes.POINTER(State), ctypes.c_uint]
lib.zmd_grapheme_break.restype = ctypes.c_int
count = 0
for lineno, line in enumerate((root / 'vendor/unicode/GraphemeBreakTest.txt').read_text().splitlines(), 1):
    tokens = line.split('#')[0].split()
    if not tokens:
        continue
    state = State()
    for i in range(0, len(tokens)-1, 2):
        expected, cp = tokens[i] == '÷', int(tokens[i+1], 16)
        actual = bool(lib.zmd_grapheme_break(ctypes.byref(state), cp))
        assert actual == expected, (lineno, hex(cp), tokens)
    count += 1
print(f'Unicode 17.0.0: {count} extended grapheme boundary cases passed')

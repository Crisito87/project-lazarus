"""lz_aes against FIPS-197 and the Python 'cryptography' package (AES-128-CBC, PS3 sector IV)."""
import os
import subprocess
import sys
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

exe = sys.argv[1]
cases = [(bytes(range(16)), bytes(16), bytes.fromhex("69c4e0d86a7b0430d8cdb78070b4c55a"))]  # FIPS-197 C.1
expect = [bytes.fromhex("00112233445566778899aabbccddeeff")]
for n in range(200):
    k, iv, pt = os.urandom(16), os.urandom(16), os.urandom(16 * (1 + n % 128))
    e = Cipher(algorithms.AES(k), modes.CBC(iv)).encryptor()
    cases.append((k, iv, e.update(pt) + e.finalize())); expect.append(pt)
inp = "".join(f"{k.hex()} {iv.hex()} {c.hex()}\n" for k, iv, c in cases)
out = subprocess.run([exe], input=inp, capture_output=True, text=True, check=True).stdout.split()
assert len(out) == len(cases) + 1, out[-3:]
for got, want in zip(out, expect):
    assert bytes.fromhex(got) == want
assert out[-1] == "0" * 16 + "0102030405060708"
print("PASS lz_aes: FIPS-197 C.1 and 200 random AES-128-CBC vectors match; PS3 sector IV layout")

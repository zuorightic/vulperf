# VUL AES-128 examples

- `aes1.hpp`: one complete AES round per VUL cycle. `encrypt(data, key)` is a
  valid-ready service; `ciphertext(data, key)` is the one-cycle valid-only
  output request. It has 10-cycle acceptance-to-output latency and accepts a
  replacement block on the final-round edge.
- `aes2.hpp`: the same interface split into S1 (SubBytes, ShiftRows and key
  expansion) and S2 (MixColumns and AddRoundKey). It maintains `s1_round` and
  `s2_round`, permits two blocks in flight, and has 20-cycle latency.

Run `make` to generate and execute both VUL simulations. The two Main files
check FIPS-197 C.1 and SP800-38A vectors, output-key echoing, overlap, and the
specified latency.

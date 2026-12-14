#!/usr/bin/env python3
"""
Generate a pre-built Aho-Corasick full DFA transition table for alib0::CredentialsFilter,
embedded at compile time via C++26 #embed.

Binary layout (little-endian):
  Header (16 bytes):
    magic:        char[4] = b"AC01"
    num_states:   uint32
    num_patterns: uint32
    reserved:     uint32 = 0
  Transition table:
    next[num_states * 256] as uint16
  State metadata:
    match_len[num_states]  as uint16 (length of longest matching prefix ending here, 0 if none)
    match_kind[num_states] as uint8  (0=none, 1=token_prefix, 2=pem_key, 3=kv_secret)
"""

from collections import deque
import os
import struct

# kind:
#   1 = token prefix (e.g. sk-..., ghp_..., AKIA..., AIza..., Bearer ...) -> redact prefix + following token chars
#   2 = PEM private key header -> redact from -----BEGIN ... up to -----END ...----- (or end of message)
#   3 = key=value / "key": secret -> keep key prefix, redact following value token
PATTERNS = [
    # API Keys & Cloud Tokens (kind = 1)
    ("sk-", 1),
    ("sk_live_", 1),
    ("sk_test_", 1),
    ("rk_live_", 1),
    ("pk_live_", 1),
    ("ghp_", 1),
    ("gho_", 1),
    ("ghu_", 1),
    ("ghs_", 1),
    ("ghr_", 1),
    ("github_pat_", 1),
    ("AKIA", 1),
    ("ASIA", 1),
    ("AIza", 1),
    ("xoxb-", 1),
    ("xoxp-", 1),
    ("xoxa-", 1),
    ("xoxr-", 1),
    ("Bearer ", 1),
    ("Basic ", 1),

    # PEM Private Keys (kind = 2)
    ("-----BEGIN RSA PRIVATE KEY-----", 2),
    ("-----BEGIN PRIVATE KEY-----", 2),
    ("-----BEGIN EC PRIVATE KEY-----", 2),
    ("-----BEGIN OPENSSH PRIVATE KEY-----", 2),
    ("-----BEGIN ENCRYPTED PRIVATE KEY-----", 2),
    ("-----BEGIN DSA PRIVATE KEY-----", 2),

    # Key=Value / JSON Secret Fields (kind = 3)
    ("api_key=", 3),
    ("apikey=", 3),
    ("api-key=", 3),
    ("API_KEY=", 3),
    ("secret=", 3),
    ("SECRET=", 3),
    ("password=", 3),
    ("PASSWORD=", 3),
    ("passwd=", 3),
    ("access_token=", 3),
    ("refresh_token=", 3),
    ("private_key=", 3),
    ("\"api_key\":", 3),
    ("\"password\":", 3),
    ("\"secret\":", 3),
    ("\"token\":", 3),
]


def build_dfa(patterns):
    # Trie nodes: each node has transitions dict, match_len, match_kind
    trans = [{}]
    match_len = [0]
    match_kind = [0]

    for pat, kind in patterns:
        raw = pat.encode("ascii")
        st = 0
        for b in raw:
            if b not in trans[st]:
                trans[st][b] = len(trans)
                trans.append({})
                match_len.append(0)
                match_kind.append(0)
            st = trans[st][b]
        if len(raw) > match_len[st]:
            match_len[st] = len(raw)
            match_kind[st] = kind

    num_states = len(trans)
    assert num_states < 65535, f"Too many states: {num_states}"

    # Build full DFA (automaton completion via BFS failure links)
    fail = [0] * num_states
    dfa = [[0] * 256 for _ in range(num_states)]
    q = deque()

    for b in range(256):
        if b in trans[0]:
            nxt = trans[0][b]
            dfa[0][b] = nxt
            fail[nxt] = 0
            q.append(nxt)
        else:
            dfa[0][b] = 0

    while q:
        u = q.popleft()
        # Propagate match metadata along failure links (prefer longer match)
        f = fail[u]
        if match_len[f] > match_len[u]:
            match_len[u] = match_len[f]
            match_kind[u] = match_kind[f]
        for b in range(256):
            if b in trans[u]:
                v = trans[u][b]
                dfa[u][b] = v
                fail[v] = dfa[f][b]
                q.append(v)
            else:
                dfa[u][b] = dfa[f][b]

    return num_states, dfa, match_len, match_kind


def main():
    num_states, dfa, match_len, match_kind = build_dfa(PATTERNS)
    out_path = os.path.join(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
        "include", "alib0", "log", "data", "credentials_ac.bin"
    )
    os.makedirs(os.path.dirname(out_path), exist_ok=True)

    with open(out_path, "wb") as f:
        f.write(struct.pack("<4sIII", b"AC01", num_states, len(PATTERNS), 0))
        for row in dfa:
            f.write(struct.pack("<256H", *row))
        f.write(struct.pack(f"<{num_states}H", *match_len))
        f.write(struct.pack(f"<{num_states}B", *match_kind))

    size_kb = os.path.getsize(out_path) / 1024.0
    print(f"Generated {out_path}: {num_states} states, {len(PATTERNS)} patterns, {size_kb:.1f} KiB")


if __name__ == "__main__":
    main()

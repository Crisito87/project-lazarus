#!/usr/bin/env python3
"""Read-only NARM/1 validator/summary (not Python ARM1, not an importer)."""
import argparse
import hashlib
import json
import struct
from pathlib import Path

UNREAD, ACQUIRED, VERIFIED, FAILED, UNCERTAIN, CONFLICT = range(6)
NAMES = ("UNREAD", "ACQUIRED", "VERIFIED", "FAILED", "UNCERTAIN", "CONFLICT")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sha(b):
    return hashlib.sha256(b).digest()


def inspect(root):
    root = Path(root)
    with (root/"map.narm").open("rb") as log, (root/"blocks.pack").open("rb") as pack:
        header = log.read(384)
        require(len(header) == 384 and header[:8] == b"LZNARM1\0"
                and sha(header[:352]) == header[352:], "bad NARM/1 header")
        props = struct.unpack_from(">QQQ7I4xQQ", header, 8)
        length, stamp, acquisition, rep, block, quantum, granule, maxpass, maxper, maxtotal, limit, reserve = props
        require(0 < quantum <= granule <= block <= 65536 and rep == 1 and length > 0 and acquisition
                and block % granule == granule % quantum == 0 and limit >= length
                and 0 < maxpass <= 32 and 0 < maxper <= 65535 and 0 < maxtotal <= 200000,
                "invalid geometry/policy")
        n = (length + granule - 1) // granule
        require(n <= 262144, "too many cells")
        states, damaged = bytearray(n), bytearray(n)
        refs, variants = {}, {}
        previous = header[352:]
        pending, observed, intent, final = None, None, False, None
        passing, passes, attempts, cur = False, 0, 0, 0
        pack_end, tail, session = 0, 0, 0
        advised = [0] * n
        for idx in range(2000001):
            data = log.read(128)
            if len(data) < 128:
                tail = len(data)
                break
            require(idx < 2000000 and not final and sha(previous + data[:96]) == data[96:],
                    f"record {idx}: hash/ordering error")
            previous = data[96:]
            tag, flag, i, num, rc, at, b, digest = struct.unpack_from(">BB2xIIIQQ32s", data)
            require(1 <= tag <= 12, f"record {idx}: unknown tag")
            if tag == 1:
                require(at and not pending, "invalid session")
                session = at
            elif tag == 2:
                require(session and not intent and not passing and not pending and passes < maxpass, "invalid pass")
                passing, cur, passes = True, 0, passes + 1
            elif tag == 3:
                require(passing and not pending, "pass end without pass")
                passing = False
            elif tag == 4:
                require(session and not intent and not pending and 0 <= i < n and 0 < num <= min(n-i, block//granule)
                        and pack_end <= at <= limit and attempts < maxtotal and flag in (0,1),
                        "invalid attempt")
                if flag:
                    require(num == 1 and states[i] in (VERIFIED, UNCERTAIN) and not damaged[i] and
                            refs.get(i,(0,0))[1] == min(granule,length-i*granule), "invalid audit")
                else:
                    require(passing and i >= cur and all(states[k] in (UNREAD,FAILED,UNCERTAIN)
                            and k not in variants for k in range(i,i+num)), "reacquisition of ineligible cells")
                    cur = i+num
                for k in range(i,i+num):
                    advised[k] += 1
                    require(advised[k] <= maxper, "cell budget exceeded")
                    states[k] = UNCERTAIN
                pack_end = at
                pending, observed, attempts = (i,num,flag), None, attempts + 1
            elif tag == 5:
                require(pending and observed is None and i == pending[0] and flag <= 7 and b <= 1,
                        "observation without attempt")
                want = min(length - i*granule,pending[1]*granule)
                if flag in (0,1):
                    require(b == 1 and at == i*granule and rc == 0 and 0 < num <= want and
                            (num == want) == (flag == 0), "untrusted observation")
                observed = num if flag in (0,1) else 0
            elif tag == 6:
                require(pending and observed is not None and pending[0] <= i < pending[0]+pending[1]
                        and states[i] == UNCERTAIN and 0 < num <= min(granule, length-i*granule)
                        and (i-pending[0])*granule+num <= observed and at == pack_end
                        and at+num <= limit and flag <= 3, "invalid data reference")
                pack_end = at+num
                if flag >= 2:
                    require(i in refs and i not in variants, "unbound variant")
                    variants[i] = at,num,digest
                    if flag == 2: states[i] = CONFLICT
                else:
                    require((num == min(granule,length-i*granule)) == (flag == 1), "invalid extent state")
                    refs[i], damaged[i] = (at,num,digest), 0
                    if flag == 1: states[i] = ACQUIRED
            elif tag == 7:
                require(i in refs and not damaged[i] and digest == refs[i][2] and
                        refs[i][1] == min(granule,length-i*granule) and
                        (states[i] == ACQUIRED or (states[i] == UNCERTAIN and pending and observed is not None
                         and pending[0] <= i < pending[0]+pending[1]
                         and (i-pending[0])*granule+refs[i][1]<=observed)), "invalid verification")
                states[i] = VERIFIED
            elif tag == 8:
                require(i in refs and not damaged[i] and not pending and not intent, "invalid quarantine")
                damaged[i] = 1
                if states[i] != CONFLICT: states[i] = UNCERTAIN
            elif tag in (9,10):
                require(pending and (tag == 10 or observed is not None), "attempt terminator without intent")
                if tag == 9:
                    for k in range(pending[0],pending[0]+pending[1]):
                        if states[k] == UNCERTAIN and k not in refs: states[k] = FAILED
                pending, observed = None,None
            elif tag == 11:
                require(not pending and not intent and states.count(VERIFIED)==n, "premature export")
                intent = True
            elif tag == 12:
                require(intent and not pending and at == length and states.count(VERIFIED)==n, "invalid final")
                final = digest
        present = pack.seek(0,2)
        require(pack_end <= present <= limit, "truncated/oversize pack")
        valid = True
        full_hash = hashlib.sha256()
        sizes = {key:0 for key in NAMES}
        for i, st in enumerate(states):
            for ref in (refs.get(i),variants.get(i)):
                if not ref:
                    continue
                at,num,digest = ref
                pack.seek(at)
                b = pack.read(num)
                if len(b)!=num or sha(b)!=digest:
                    valid = False
                    if st != CONFLICT: st = UNCERTAIN
                elif final and ref == refs.get(i):
                    full_hash.update(b)
            sizes[NAMES[st]] += min(granule,length-i*granule)
        output_ok = False
        if final and valid and not tail and not pending and full_hash.digest() == final:
            h=hashlib.sha256()
            result=root/"result.candidate"
            if result.is_file() and result.stat().st_size==length:
                with result.open("rb") as f:
                    for b in iter(lambda:f.read(1<<20),b""): h.update(b)
                output_ok=h.digest()==final
        strings=[header[a:b].split(b"\0",1)[0].decode("ascii") for a,b in ((80,96),(96,112),(112,304))]
        return dict(format="NARM/1", title=strings[0], revision=strings[1], file=strings[2],
                    fingerprint=header[304:336].hex(), acquisition=acquisition, stamp=stamp,
                    logical_size=length, pass_number=passes, attempts=attempts, states=sizes,
                    pack_bytes=present,pending_or_torn=bool(pending or tail),
                    stored_digest_validation="MATCH" if valid else "MISMATCH",
                    export="COMPLETE_AT_INSPECTION" if output_ok else "NOT_CONFIRMED",
                    sha256=final.hex() if output_ok else None)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("job",type=Path)
    try:
        print(json.dumps(inspect(p.parse_args().job),indent=2))
    except (OSError,ValueError) as e:
        p.exit(1, f"NARM inspection stopped: {e}\n")

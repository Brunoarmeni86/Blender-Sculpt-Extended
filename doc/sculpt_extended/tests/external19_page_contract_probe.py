"""Detached page publication contract, not native Blender or a physical RAM budget."""
from dataclasses import dataclass
from types import MappingProxyType
import random

@dataclass(frozen=True)
class Page:
    domain: str
    level: int
    samples: int
    payload: bytes

@dataclass(frozen=True)
class Root:
    owner: object
    revision: int
    pages: object

WIDTH = {'high': 12, 'color': 16, 'mask': 4}

def valid(key, p):
    return (len(key) == 3 and key[0] == p.domain and p.domain in WIDTH
            and key[1] > 0 and key[2] > 0 and 1 <= p.level <= 9
            and p.samples == ((1 << (p.level - 1)) + 1)**2
            and len(p.payload) == WIDTH[p.domain] * p.samples)

def charge(roots):
    # Count distinct immutable byte allocations, not logical keys or roots.
    return sum(len(x) for x in {id(p.payload): p.payload for r in roots for p in r.pages.values()}.values())

def publish(current, expected, edits, retained, budget):
    if current.owner is not expected.owner:
        return 'foreign', current
    if current is not expected:
        return 'stale', current
    if any(r.owner is not current.owner for r in retained):
        return 'foreign', current
    keys = [k for k, _, _ in edits]
    if not keys or len(set(keys)) != len(keys):
        return 'invalid', current
    # Fixed-layout replacement model: no new keys or level changes.
    for key, candidate, independent in edits:
        old = current.pages.get(key)
        if (old is None or candidate is independent or candidate != independent
                or not valid(key, candidate) or (old.level, old.samples) != (candidate.level, candidate.samples)):
            return 'invalid', current
    next_pages = dict(current.pages)
    changed = False
    for key, candidate, _ in edits:
        if candidate != next_pages[key]:
            changed = True
            next_pages[key] = Page(candidate.domain, candidate.level, candidate.samples, bytes(bytearray(candidate.payload)))
    next_root = Root(current.owner, current.revision + 1, MappingProxyType(next_pages))
    if charge([current, next_root, *retained]) > budget:
        return 'budget', current
    return ('published', next_root) if changed else ('unchanged', current)

def run():
    rng = random.Random(42)
    checks = 0
    for _ in range(1000):
        pages = {}
        for domain, width in WIDTH.items():
            for i in range(1, rng.randrange(3, 10)):
                pages[(domain, i, 1)] = Page(domain, 3, 25, rng.randbytes(width*25))
        owner = object()
        original = Root(owner, 1, MappingProxyType(pages.copy()))
        root = original
        witness = {k: (p, p.payload, bytes(p.payload)) for k, p in original.pages.items()}
        key = rng.choice(list(pages))
        old = pages[key]
        retained = []
        for j in range(3):
            data = bytes([j+1]) * len(old.payload)
            c = Page(old.domain, 3, 25, data)
            independent = Page(c.domain, 3, 25, bytes(bytearray(data)))
            edit = [(key,c,independent)]
            budget = charge([root,*retained]) + len(data)
            assert publish(root,root,edit,retained,budget-1) == ('budget',root)
            status, new = publish(root,root,edit,retained,budget)
            assert status == 'published' and new.pages[key] == c and new.pages[key] is not c
            assert all(new.pages[k] is p for k,p in root.pages.items() if k != key)
            assert charge([root,new,*retained]) == budget
            assert publish(new,root,edit,retained,budget) == ('stale',new)
            assert publish(root,root,edit+edit,retained,budget) == ('invalid',root)
            bad = Page(c.domain, 3, 25, data[:-1])
            assert publish(root,root,[(key,bad,Page(bad.domain,3,25,bad.payload))],retained,budget) == ('invalid',root)
            other = Page(c.domain, 2, 9, bytes(WIDTH[c.domain]*9))
            assert publish(root,root,[(key,other,Page(other.domain,2,9,other.payload))],retained,budget) == ('invalid',root)
            foreign = Root(object(), root.revision, root.pages)
            assert publish(root,foreign,edit,retained,budget) == ('foreign',root)
            assert publish(new,new,edit,[root,*retained],budget) == ('unchanged',new)
            retained.append(root)
            root = new
            checks += 1
        for k,(page,payload,exact) in witness.items():
            assert original.pages[k] is page and page.payload is payload and page.payload == exact
        assert original.revision == 1 and root.revision == 4
    print(f'{checks}/3000 multichannel publication rounds PASS; retained originals, malformed extent, layout, duplicate, foreign, stale, budget and no-op checks')
    print('Payload-only accounting; candidate inputs, metadata, temporary allocations and native lifetime excluded.')

if __name__ == '__main__':
    run()

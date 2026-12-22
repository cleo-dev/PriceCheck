"""Builds Plugins/PriceCheck/data/{stats,items}.json from Exiled Exchange 2's English data (MIT).

    python tools/build_data.py            downloads the current data from GitHub
    python tools/build_data.py <folder>   reads stats.ndjson and items.ndjson from a folder

Run it after a big game patch, once Exiled Exchange 2 has updated, and publish a new version.
"""
import json
import sys
import urllib.request
from pathlib import Path

SOURCE = 'https://raw.githubusercontent.com/Kvan7/Exiled-Exchange-2/master/renderer/public/data/en/'
OUT = Path(__file__).resolve().parents[1] / 'Plugins' / 'PriceCheck' / 'data'
NAMESPACES = {'ITEM': 'I', 'GEM': 'G', 'UNIQUE': 'U'}


def read_lines(name):
    if len(sys.argv) > 1:
        text = (Path(sys.argv[1]) / name).read_text(encoding='utf-8')
    else:
        with urllib.request.urlopen(SOURCE + name, timeout=60) as response:
            text = response.read().decode('utf-8')
    return [json.loads(line) for line in text.splitlines() if line.strip()]


def convert_stat(stat, condition):
    trade = stat.get('trade') or {}
    ids = {kind: values[0] for kind, values in (trade.get('ids') or {}).items() if values}
    if not ids:
        return None
    matchers = []
    for matcher in stat['matchers']:
        # [text, constant value or null, 1 when the text states the negated value]
        tail = [matcher.get('value'), 1 if matcher.get('negate') else 0]
        matchers.append([matcher['string'], *tail])
        if matcher.get('advanced'):
            matchers.append([matcher['advanced'], *tail])
    out = {'r': stat['ref'], 't': ids, 'b': stat.get('better', 1), 'm': matchers}
    if stat.get('dp'):
        out['d'] = 1
    if trade.get('option'):
        out['o'] = 1
    if trade.get('inverted'):
        out['i'] = 1
    if (stat.get('id') or '').startswith('local_'):
        out['l'] = 1
    # Which item a text belongs to when several stats share it: a category, rarity or item name,
    # or {modifier type: category}.
    if condition is not None:
        out['c'] = condition
    return out


def build_stats(lines):
    stats = []
    for line in lines:
        if 'stats' in line:
            tests = line['resolve'].get('test') or [None] * len(line['stats'])
            pairs = zip(line['stats'], tests)
        else:
            pairs = [(line, None)]
        stats += [s for s in (convert_stat(stat, test) for stat, test in pairs) if s]
    return stats


def build_items(lines):
    items, seen = [], set()
    for line in lines:
        name = line.get('refName')
        if not name or line['namespace'] not in NAMESPACES:
            continue
        item = (NAMESPACES[line['namespace']], name,
                (line.get('craftable') or {}).get('category', ''),
                line.get('tradeTag', ''),
                (line.get('unique') or {}).get('base', ''))
        if item not in seen:
            seen.add(item)
            items.append(item)
    return items


def write(name, data):
    path = OUT / name
    path.write_text(json.dumps(data, ensure_ascii=False, separators=(',', ':')), encoding='utf-8', newline='\n')
    print(f'{path}: {len(data)} entries, {path.stat().st_size // 1024} KiB')


if __name__ == '__main__':
    stats = build_stats(read_lines('stats.ndjson'))
    items = build_items(read_lines('items.ndjson'))
    if len(stats) < 1000 or len(items) < 1000:
        sys.exit('The source data looks incomplete; nothing was written.')
    OUT.mkdir(parents=True, exist_ok=True)
    write('stats.json', stats)
    write('items.json', items)

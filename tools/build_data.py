"""Builds Plugins/PriceCheck/data/ from Exiled Exchange 2's data (MIT).

    python tools/build_data.py            downloads the current data from GitHub
    python tools/build_data.py <folder>   reads <folder>/<language>/{stats.ndjson,items.ndjson,client_strings.js}

stats.json, items.json and icons.json are the English tables; everything the plugin searches for is
named in English. lang/<code>.json has what the game writes in another language: the words of a
copied item, its classes, the text of each stat and the name of each item. It names the stats and
items of the English tables, not their place there, so files of different days fit together.

The data workflow runs it every day, for the next version of the plugin. The manifest's date moves
only when something changed.
"""
import datetime
import hashlib
import json
import re
import sys
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SOURCE = 'https://raw.githubusercontent.com/Kvan7/Exiled-Exchange-2/master/renderer/public/data/'
OUT = Path(__file__).resolve().parents[1] / 'Plugins' / 'PriceCheck' / 'data'
IMAGES = 'https://web.poecdn.com'
CLASSES = Path(__file__).with_name('item_classes.json')     # {code: {class as the game writes it: in English}}
# The plugin's code of each game language (as in ../Plugins/PriceCheck/lang) and the source's folder.
LANGUAGES = {'pt_BR': 'pt', 'ru': 'ru', 'es': 'es', 'ko': 'ko', 'de': 'de', 'fr': 'fr', 'ja': 'ja', 'th': 'th'}
NAMESPACES = {'ITEM': 'I', 'GEM': 'G', 'UNIQUE': 'U'}


def read_text(name):
    if len(sys.argv) > 1:
        return (Path(sys.argv[1]) / name).read_text(encoding='utf-8')
    with urllib.request.urlopen(SOURCE + name, timeout=60) as response:
        return response.read().decode('utf-8')


def parse_lines(text):
    return [json.loads(line) for line in text.split('\n') if line.strip()]


def unfinished(name):
    """What the game's data has but the game does not."""
    return 'DNT' in re.split(r'[^A-Z]+', name) or name == 'INCOMPLETE'


def convert_stat(stat, condition):
    trade = stat.get('trade') or {}
    ids = {kind: values[0] for kind, values in (trade.get('ids') or {}).items() if values}
    if not ids or unfinished(stat['ref']):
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
        if not name or line['namespace'] not in NAMESPACES or unfinished(name):
            continue
        item = (NAMESPACES[line['namespace']], name,
                (line.get('craftable') or {}).get('category', ''),
                line.get('tradeTag', ''),
                (line.get('unique') or {}).get('base', ''))
        if item not in seen:
            seen.add(item)
            items.append(item)
    return items


def build_icons(lines):
    """{"I" + name: [path of the picture on the game's image server, cells wide, cells high]}"""
    icons = {}
    for line in lines:
        name, icon = line.get('refName'), line.get('icon', '')
        if name and not unfinished(name) and line['namespace'] in NAMESPACES and icon.startswith(IMAGES + '/gen/image/'):
            icons.setdefault(NAMESPACES[line['namespace']] + name,
                             [icon[len(IMAGES):], line.get('w', 1), line.get('h', 1)])
    return icons


# ---- Other languages of the game ---------------------------------------------------------------

# The words of a copied item: ours and the source's name of each. "Item Level: " is kept as "Item Level".
LABELS = {
    'itemClass': 'ITEM_CLASS', 'rarity': 'RARITY', 'itemLevel': 'ITEM_LEVEL', 'gemLevel': 'GEM_LEVEL',
    'stackSize': 'STACK_SIZE', 'sockets': 'SOCKETS', 'quality': 'QUALITY', 'physicalDamage': 'PHYSICAL_DAMAGE',
    'elementalDamage': 'ELEMENTAL_DAMAGE', 'fireDamage': 'FIRE_DAMAGE', 'coldDamage': 'COLD_DAMAGE',
    'lightningDamage': 'LIGHTNING_DAMAGE', 'critChance': 'CRIT_CHANCE', 'attackSpeed': 'ATTACK_SPEED',
    'reloadTime': 'RELOAD_SPEED', 'armour': 'ARMOUR', 'evasion': 'EVASION', 'energyShield': 'ENERGY_SHIELD',
    'ward': 'RUNIC_WARD', 'block': 'BLOCK_CHANCE', 'spirit': 'BASE_SPIRIT', 'required': 'REQUIRES',
    'grantsSkill': 'GRANTS_SKILL', 'revives': 'WAYSTONE_REVIVES', 'packSize': 'WAYSTONE_PACK_SIZE',
    'dropRarity': 'WAYSTONE_RARITY', 'monsterRarity': 'WAYSTONE_MONSTER_RARITY',
    'monsterEffect': 'WAYSTONE_EFFECTIVENESS', 'waystoneChance': 'WAYSTONE_DROP_CHANCE',
}
WORDS = {
    'normal': 'RARITY_NORMAL', 'quest': 'RARITY_QUEST', 'magic': 'RARITY_MAGIC', 'rare': 'RARITY_RARE',
    'unique': 'RARITY_UNIQUE', 'currency': 'RARITY_CURRENCY', 'gem': 'RARITY_GEM', 'corrupted': 'CORRUPTED',
    'twiceCorrupted': 'DOUBLE_CORRUPTED', 'unmodifiable': 'UNMODIFIABLE', 'mirrored': 'MIRRORED',
    'sanctified': 'SANCTIFIED', 'fracturedItem': 'FRACTURED_ITEM', 'cannotUse': 'CANNOT_USE_ITEM',
    'unscalable': 'UNSCALABLE_VALUE', 'prefix': 'PREFIX_MODIFIER', 'suffix': 'SUFFIX_MODIFIER',
    'implicit': 'IMPLICIT_MODIFIER', 'enhancement': 'ENCHANT_MODIFIER', 'corruption': 'CORRUPTED_MODIFIER',
    'crafted': 'CRAFTED_MODIFIER', 'fractured': 'FRACTURED_MODIFIER', 'desecrated': 'DESECRATED_MODIFIER',
}
# The source lacks this one.
CHAOS_DAMAGE = {'de': 'Chaosschaden', 'fr': 'Dégâts de Chaos', 'es': 'Daño de caos', 'pt_BR': 'Dano de Caos', 'ru': 'Урон хаосом',
                'ko': '카오스 피해', 'ja': '混沌ダメージ', 'th': 'ความเสียหายเคออส'}

# What the game writes around the name of a superior item and the source lacks.
SUPERIOR = {'pt_BR': [['', ' de Qualidade Superior']]}


def clean(text):
    """As GameData.cpp's CleanLine makes a line of the game: plain spaces, no filler, no markup, no space at the ends of its lines."""
    text = text.replace('\u00a0', ' ').replace('\u202f', ' ').replace('\u3164', '').replace('\u200b', '')
    text = re.sub(r'<[^<>]*>\{([^{}]*)\}', r'\1', text)
    return '\n'.join(line.strip() for line in text.split('\n'))


def client_strings(text):
    """{name: text} and {name: pattern} of client_strings.js."""
    unescape = lambda s: re.sub(r'\\(.)', r'\1', s)
    texts = {k: unescape(v) for k, v in re.findall(r"^  (\w+): '((?:[^'\\]|\\.)*)',$", text, re.M)}
    patterns = dict(re.findall(r'^  (\w+): /(.*)/,$', text, re.M))
    return texts, patterns


def around(pattern):
    """'^(?:A|B) (.*)$' -> [['A ', ''], ['B ', '']]: what stands before and after an item's name."""
    before, after = pattern[1:-1].split('(.*)')

    def alternatives(part):
        match = re.fullmatch(r'(.*?)\(\?:([^()]*)\)(.*)', part)
        texts = [match[1] + a + match[3] for a in match[2].split('|')] if match else [part]
        return list(dict.fromkeys(re.sub(r'\\(.)', r'\1', t) for t in texts))
    return [[b, a] for b in alternatives(before) for a in alternatives(after)]


def build_words(code, text):
    texts, patterns = client_strings(text)
    words = {ours: clean(texts[theirs]).rstrip('：: ') for ours, theirs in LABELS.items()}
    words |= {ours: clean(texts[theirs]).rstrip('：:« ') for ours, theirs in WORDS.items()}
    words['chaosDamage'] = CHAOS_DAMAGE[code]
    words['level'] = re.search(r'\(\?:(\w[^\[(]*)\[', patterns['REQUIRES_LINE'])[1].strip()
    words['tier'] = re.search(r'\\\(([^\\(]*?)\s*: \(\?<tier>', patterns['MODIFIER_LINE'])[1]
    words['unidentified'] = re.match(r'\^([^(\\]+)', patterns['UNIDENTIFIED'])[1].strip()
    words['superior'] = SUPERIOR.get(code, []) + around(patterns['ITEM_SUPERIOR'])
    words['exceptional'] = around(patterns['ITEM_EXCEPTIONAL'])
    if not all(words.values()):
        sys.exit(f'{code}: a word is missing: {[k for k, v in words.items() if not v]}')
    return words


# How each language says that a number goes up or down.
UP_DOWN = {
    'en': (r'\bincreased\b|\bmore\b|\bfaster\b', r'\breduced\b|\bless\b|\bslower\b'),
    'pt_BR': (r'aumentad|acrescid|\bmais\b(?! devagar)', r'reduzid|redução|\bmenos\b|devagar'),
    'ru': (r'увеличен|усилен|повышен|ускорен|больше', r'уменьшен|ослаблен|снижен|замедлен|сокращ|меньше'),
    'es': (r'aumentad|\bmás\b(?! despacio| lent)', r'reducid|\bmenos\b|despacio|\blent[oa]'),
    'ko': (r'증가|증폭|빨라', r'감소|감폭|느려'),
    'de': (r'erhöht|vergrößert|verstärkt|verlängert|schneller|\bmehr\b', r'verringert|reduziert|verkleinert|verkürzt|langsamer|weniger'),
    'fr': (r'augmentation|supplémentaire|accru|\bplus\b(?! lent)', r'réduction|réduit|\bmoins\b|\blent'),
    'ja': (r'増加|上昇|増幅|速く', r'減少|低下|減幅|遅く|短縮'),
    'th': (r'เพิ่ม', r'ลด'),
}
# Plain texts the words above do not tell: the Thai game says "reduced" of the bonus, and the Spanish
# has "menos" for the distance.
PLAIN = {
    'th': {'ลดประสิทธิภาพการสำรองพลังวิญญาณของ สกิล #%'},
    'es': {'Los proyectiles tienen la probabilidad de impacto crítico aumentada un #% contra los enemigos que estén a menos de 6 m'},
}


def direction(code, text):
    """1 when the number goes up, -1 when it goes down, 0 when the text says neither or both."""
    up, down = (bool(re.search(words, text, re.IGNORECASE)) for words in UP_DOWN[code])
    return up - down


def numbered_texts(texts):
    return [t for t in texts if '#' in t[0] and t[1] is None]


def plain_direction(english):
    """Where the plain number of a stat goes, by most of its English texts. Not always up: some
    stats of the site are the "less" of a "more"."""
    votes = sum(direction('en', t[0]) * (-1 if t[2] else 1) for t in numbered_texts(english))
    return (votes > 0) - (votes < 0)


def fix_signs(code, texts, english, plain):
    """The source marks some plain texts ("increased") as the negated ones ("reduced"), or the
    reverse. `plain` is the stat's plain_direction."""
    numbered = numbered_texts(texts)
    for text in numbered:
        if text[0] in PLAIN.get(code, ()):
            text[2] = 0
        elif plain and direction(code, text[0]):
            text[2] = int(plain != direction(code, text[0]))
    # Without such words: the only text, marked as the negated one of a text that is not there.
    if len(numbered) == 1 and numbered[0][2] and not (plain and direction(code, numbered[0][0])) and any(not t[2] for t in numbered_texts(english)):
        numbered[0][2] = 0


def build_language(code, stats, item_lines, words, classes, english):
    known = {(s['r'], min(s['t'].values())): place for place, s in enumerate(english)}
    rows = [[s['r'], min(s['t'].values()), list(map(list, dict.fromkeys((clean(m[0]), m[1], m[2]) for m in s['m'])))] for s in stats]
    for row in rows:
        if (row[0], row[1]) in known:
            texts = english[known[row[0], row[1]]]['m']
            fix_signs(code, row[2], texts, plain_direction(texts))
    # Where two stats share a text the parser goes by their order.
    rows = sorted((row for row in rows if (row[0], row[1]) in known), key=lambda row: known[row[0], row[1]])
    names = [(NAMESPACES[line['namespace']], clean(line['name']), line['refName']) for line in item_lines
             if line.get('refName') and line.get('name') and line['namespace'] in NAMESPACES and not unfinished(line['refName'])]
    if len(rows) < len(english) * 0.95 or len(names) < 4000:
        sys.exit(f'{code}: the source data looks incomplete; nothing was written.')
    return {'code': code, 'words': words, 'classes': classes, 'stats': rows,
            'items': [list(n) for n in dict.fromkeys(names) if n[1] != n[2]]}


def write(name, data):
    path = OUT / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, separators=(',', ':')), encoding='utf-8', newline='\n')
    print(f'{path}: {len(data)} entries, {path.stat().st_size // 1024} KiB')


def write_manifest(names):
    path = OUT / 'manifest.json'
    files = {name: hashlib.sha256((OUT / name).read_bytes()).hexdigest() for name in names}
    if path.exists() and json.loads(path.read_text(encoding='utf-8')).get('files') == files:
        print('Nothing changed.')
        return
    write('manifest.json', {'format': 1, 'date': datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M'), 'files': files})


if __name__ == '__main__':
    folders = ['en', *LANGUAGES.values()]
    wanted = [f'{f}/{n}' for f in folders for n in ('stats.ndjson', 'items.ndjson', 'client_strings.js')]
    with ThreadPoolExecutor(6) as pool:
        texts = dict(zip(wanted, pool.map(read_text, wanted)))
    stats = build_stats(parse_lines(texts['en/stats.ndjson']))
    item_lines = parse_lines(texts['en/items.ndjson'])
    for stat in stats:
        fix_signs('en', stat['m'], stat['m'], plain_direction(stat['m']))
    items, icons = build_items(item_lines), build_icons(item_lines)
    if len(stats) < 1000 or len(items) < 1000:
        sys.exit('The source data looks incomplete; nothing was written.')
    classes = json.loads(CLASSES.read_text(encoding='utf-8'))
    languages = {f'lang/{code}.json': build_language(code, build_stats(parse_lines(texts[f'{folder}/stats.ndjson'])),
                                                     parse_lines(texts[f'{folder}/items.ndjson']),
                                                     build_words(code, texts[f'{folder}/client_strings.js']), classes[code], stats)
                 for code, folder in LANGUAGES.items()}
    write('stats.json', stats)
    write('items.json', items)
    write('icons.json', icons)
    for name, data in languages.items():
        write(name, data)
    write_manifest(['stats.json', 'items.json', 'icons.json', *languages])

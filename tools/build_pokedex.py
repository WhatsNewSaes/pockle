#!/usr/bin/env python3
"""Pokedex: the first 151 Pokemon from PokeAPI as files for the board's data partition.

  .tools/venv/bin/python tools/build_pokedex.py [--legacy]

Downloads once into .tools/pokedex/ (PokeAPI JSON, official artwork, cries) and writes
.tools/pokedex/out/, which tools/upload_bible.sh copies to /dex on the board:
  index.json   [[1,"Bulbasaur"],...]  kept in RAM for the list and voice
  dex.bin      every Pokemon's three parts in one file (453 small files would waste over a
               megabyte of 4 KB blocks): "DEX1", a uint16 count, then per Pokemon three
               (uint32 offset, uint32 length) pairs, little-endian, then the parts:
    card       JSON: genus, types, height, weight, the Red/Blue entry, weaknesses and strengths on
               the Red/Blue type chart, catch rate, where to find it in Red/Blue/Yellow, evolutions
    plate      the artwork as a 1-bit plate (the scene format: tools/build_scenes.py)
    cry        mono 8-bit mu-law at 12 kHz (--legacy: the Game Boy cries)
  icons.bin    the list's sprites: "ICN1", a uint16 count, a uint8 size (48), then per Pokemon
               48x48 1-bit rows (ink=1), from the Pokemon Yellow sprites
The artwork, cries and entries belong to Nintendo, Game Freak and Creatures; they are built
locally for a home board and never committed (the repository is public).
"""
import concurrent.futures, json, pathlib, re, struct, subprocess, sys, urllib.request, zlib
import numpy as np
from PIL import Image, ImageEnhance, ImageFilter

ROOT = pathlib.Path(__file__).resolve().parent.parent
CACHE = ROOT / '.tools/pokedex'; OUT = CACHE / 'out'
COUNT = 151; ART = 280; RATE = 12000; ICON = 48
LEGACY = '--legacy' in sys.argv
for d in ('api', 'art', 'cries', 'gb'): (CACHE / d).mkdir(parents=True, exist_ok=True)
OUT.mkdir(exist_ok=True)

def get(url, path):
    path = CACHE / path
    if not path.exists() or path.stat().st_size == 0:
        req = urllib.request.Request(url, headers={'User-Agent': 'pockle-build'})
        path.write_bytes(urllib.request.urlopen(req, timeout=30).read())
    return path

def fetch_all():
    jobs = []
    for n in range(1, COUNT + 1):
        jobs += [(f'https://pokeapi.co/api/v2/pokemon/{n}', f'api/p{n}.json'),
                 (f'https://pokeapi.co/api/v2/pokemon-species/{n}', f'api/s{n}.json'),
                 (f'https://pokeapi.co/api/v2/pokemon/{n}/encounters', f'api/e{n}.json'),
                 (f'https://raw.githubusercontent.com/PokeAPI/sprites/master/sprites/pokemon/other/official-artwork/{n}.png', f'art/{n}.png'),
                 (f'https://raw.githubusercontent.com/PokeAPI/sprites/master/sprites/pokemon/versions/generation-i/yellow/transparent/{n}.png', f'gb/{n}.png'),
                 (f'https://raw.githubusercontent.com/PokeAPI/cries/main/cries/pokemon/{"legacy" if LEGACY else "latest"}/{n}.ogg', f'cries/{n}-{"legacy" if LEGACY else "latest"}.ogg')]
    jobs += [(f'https://pokeapi.co/api/v2/type/{t}', f'api/t-{t}.json') for t in TYPES]
    with concurrent.futures.ThreadPoolExecutor(12) as pool: list(pool.map(lambda j: get(*j), jobs))
    chains = {json.loads((CACHE / f'api/s{n}.json').read_text())['evolution_chain']['url'] for n in range(1, COUNT + 1)}
    with concurrent.futures.ThreadPoolExecutor(12) as pool:
        list(pool.map(lambda u: get(u, 'api/c' + u.rstrip('/').split('/')[-1] + '.json'), chains))

def ascii_(s):
    for k, v in {'é': 'e', 'É': 'E', '♀': ' F', '♂': ' M', '’': "'", '‘': "'", '“': '"', '”': '"', '—': ' - ', '­': ''}.items(): s = s.replace(k, v)
    return ''.join(c if 32 <= ord(c) < 127 else ' ' for c in s)

def english(entries, key):
    return next((e[key] for e in entries if e['language']['name'] == 'en'), '')

def species_id(url): return int(url.rstrip('/').split('/')[-1])

def how(details):
    """How a stage is reached, the Red/Blue way: a level, a stone, or a trade."""
    for d in details:
        if d.get('min_level'): return f'LV {d["min_level"]}'
        if d.get('item'): return d['item']['name'].replace('-', ' ').upper()
        if d['trigger']['name'] == 'trade': return 'TRADE'
    return ''

def chain_stages(chain):
    """The evolution line as stages of (number, how): [[(4, '')], [(5, 'LV 16')], [(6, 'LV 36')]], first 151 only."""
    stages = []; level = [chain['chain']]
    while level:
        here = [[species_id(s['species']['url']), how(s['evolution_details'])] for s in level if species_id(s['species']['url']) <= COUNT]
        if here: stages.append(here)
        level = [t for s in level for t in s['evolves_to']]
    return stages

# The fifteen types of Red and Blue, and the Red/Blue type chart: a type's generation-i past damage
# relations where PokeAPI keeps them (Ghost could not touch Psychic; Bug and Poison hit each other hard).
TYPES = ['normal', 'fire', 'water', 'electric', 'grass', 'ice', 'fighting', 'poison', 'ground', 'flying', 'psychic', 'bug', 'rock', 'ghost', 'dragon']
def type_chart():
    chart = {}
    for t in TYPES:
        d = json.loads((CACHE / f'api/t-{t}.json').read_text())
        past = sorted(d.get('past_damage_relations', []), key=lambda e: species_id(e['generation']['url']))
        rel = past[0]['damage_relations'] if past else d['damage_relations']
        row = {u: 1.0 for u in TYPES}
        for key, mult in (('double_damage_to', 2.0), ('half_damage_to', 0.5), ('no_damage_to', 0.0)):
            for u in rel[key]:
                if u['name'] in row: row[u['name']] = mult
        chart[t] = row
    return chart

def matchups(types, chart):
    """WEAK TO: attacking types that do double or more ([type, 2 or 4], strongest first); STRONG VS: types its own types hit hard."""
    types = [t.lower() for t in types]; weak = []
    for a in TYPES:
        m = 1.0
        for t in types: m *= chart[a][t]
        if m >= 2: weak.append([a.upper(), int(m)])
    weak.sort(key=lambda w: -w[1])
    strong = [u.upper() for u in TYPES if any(chart[t][u] >= 2 for t in types)]
    return weak, strong

def catch_word(rate):
    return 'EASY' if rate >= 150 else 'MEDIUM' if rate >= 75 else 'HARD' if rate >= 30 else 'VERY HARD'

def place(area):
    """'kanto-route-2-north-towards-pewter-city' -> 'ROUTE 2'; floors and safari zone areas fold together."""
    a = re.sub(r'^kanto-', '', area); a = re.sub(r'-area$', '', a); a = re.sub(r'-b?\d+f$', '', a)
    special = {'celadon-city-prize-corner': 'CELADON GAME CORNER', 'celadon-city-celadon-mansion': 'CELADON MANSION', 'cinnabar-island-cinnabar-lab': 'CINNABAR LAB',
               'saffron-city-fighting-dojo': 'FIGHTING DOJO', 'saffron-city-silph-co': 'SILPH CO', 'vermilion-city-ss-anne-dock': 'VERMILION CITY',
               'digletts-cave': "DIGLETT'S CAVE", 'mt-moon': 'MT. MOON', 'victory-road-2': 'VICTORY ROAD', 'route-3-pokemon-center': 'ROUTE 4 POKEMON CENTER',
               'route-4-pokemon-center': 'ROUTE 4 POKEMON CENTER'}
    if a in special: return special[a]
    if a.startswith('safari-zone'): return 'SAFARI ZONE'
    a = re.sub(r'^sea-route', 'route', a); a = re.sub(r'^(route-\d+)-.*', r'\1', a)
    return a.replace('-', ' ').upper()

METHOD = {'walk': '', 'static': '', 'surf': 'SURF', 'old-rod': 'FISHING', 'good-rod': 'FISHING', 'super-rod': 'FISHING',
          'gift': 'GIFT', 'npc-trade': 'TRADE', 'pokeflute': 'POKE FLUTE'}
def versions(vs):
    vs = [v for v in ('red', 'blue', 'yellow') if v in vs]
    return '' if len(vs) == 3 else '/'.join(v.upper() for v in vs)

def where(n, stages, names):
    """Where to find it in Red, Blue and Yellow: 'VIRIDIAN FOREST, POWER PLANT (RED/BLUE); GIFT: PALLET TOWN (YELLOW)'."""
    found = {}  # place -> (methods, versions), in PokeAPI's order
    for a in json.loads((CACHE / f'api/e{n}.json').read_text()):
        for v in a['version_details']:
            if v['version']['name'] not in ('red', 'blue', 'yellow'): continue
            pl = place(a['location_area']['name']); ms, vs = found.setdefault(pl, (set(), set()))
            vs.add(v['version']['name'])
            for d in v['encounter_details']: ms.add(METHOD.get(d['method']['name'], ''))
    groups = {}
    for pl, (ms, vs) in found.items():
        m = 'PRIZE' if pl == 'CELADON GAME CORNER' else ' OR '.join(sorted(x for x in ms if x)) if '' not in ms else ''
        groups.setdefault((m, versions(vs)), []).append(pl)
    if not groups:
        prev = next((stages[i - 1][0] for i, st in enumerate(stages) if i and any(x[0] == n for x in st)), None)
        if prev:
            h = next(x[1] for st in stages for x in st if x[0] == n)
            return f'EVOLVE {names[prev[0]].upper()}' + (f' ({h})' if h else '')
        return 'ONLY FROM SPECIAL EVENTS' if n == 151 else 'NOT FOUND IN THE WILD'
    out = []  # walking first, then the longest lists; at most about 150 characters (three short lines on the card)
    for (m, v), pls in sorted(groups.items(), key=lambda g: (g[0][0] != '', -len(g[1]))):
        more = f' +{len(pls) - 3} MORE' if len(pls) > 3 else ''
        seg = (f'{m}: ' if m else '') + ', '.join(pls[:3]) + more + (f' ({v})' if v else '')
        if out and len('; '.join(out + [seg])) > 150: break
        out.append(seg)
    return '; '.join(out)

def evolutions(chain, names):
    """'BULBASAUR > IVYSAUR (LV 16) > VENUSAUR (LV 32)', keeping only the first 151."""
    stages = []; level = [chain['chain']]
    while level:
        here = [(names[species_id(s['species']['url'])], how(s['evolution_details'])) for s in level if species_id(s['species']['url']) <= COUNT]
        if here: stages.append(', '.join(n.upper() + (f' ({h})' if h and stages else '') for n, h in here))
        level = [t for s in level for t in s['evolves_to']]
    return ' > '.join(stages) if len(stages) > 1 else 'DOES NOT EVOLVE'

def red_blue_types(p):
    """The types from Red and Blue: past_types holds a Pokemon's types up to a generation (Clefairy was Normal, Magnemite Electric)."""
    past = sorted(p.get('past_types', []), key=lambda e: species_id(e['generation']['url']))
    return past[0]['types'] if past else p['types']

def plate(n, text):
    im = Image.open(CACHE / f'art/{n}.png').convert('RGBA'); im = im.crop(im.getchannel('A').getbbox())
    im.thumbnail((ART, ART), Image.Resampling.LANCZOS)
    w, h = im.size; pad = 4
    bg = Image.new('RGBA', (w + 2 * pad, h + 2 * pad), 'white'); bg.alpha_composite(im, (pad, pad))
    gray = ImageEnhance.Brightness(ImageEnhance.Contrast(bg.convert('L')).enhance(1.3)).enhance(1.1)
    dots = np.array(gray.convert('1').convert('L'))  # Floyd-Steinberg
    edges = np.array(bg.convert('L').filter(ImageFilter.FIND_EDGES))
    alpha = np.array(Image.new('L', bg.size, 0).copy()); a = np.array(bg.getchannel('A'))
    ink = (dots < 128) | (edges > 60)  # dither, plus a dark outline so the shape reads at arm's length
    ink[:pad, :] = ink[-pad:, :] = False; ink[:, :pad] = ink[:, -pad:] = False
    h2, w2 = ink.shape; rows = np.packbits(ink, axis=1).tobytes()
    t = ascii_(text).encode()[:255]
    return struct.pack('<HHH', w2, h2, len(t)) + t + zlib.compress(rows, 9)

def icon(n):
    """The Game Boy sprite in a 48x48 square: black and dark gray are ink, light gray a checkerboard."""
    im = Image.open(CACHE / f'gb/{n}.png').convert('RGBA'); im = im.crop(im.getchannel('A').getbbox())
    if max(im.size) > ICON: im.thumbnail((ICON, ICON), Image.Resampling.NEAREST)
    g = np.array(im.convert('L')); shown = np.array(im.getchannel('A')) > 0
    yy, xx = np.indices(g.shape); ink = shown & ((g < 100) | ((g < 200) & ((xx + yy) % 2 == 0)))
    square = np.zeros((ICON, ICON), bool); h, w = ink.shape
    square[ICON - h:, (ICON - w) // 2:(ICON - w) // 2 + w] = ink  # standing on the bottom edge
    return np.packbits(square, axis=1).tobytes()

def mulaw(n):
    """The cry at 12 kHz, peak-normalized, as 8-bit mu-law (G.711): about 12 KB a second."""
    src = CACHE / f'cries/{n}-{"legacy" if LEGACY else "latest"}.ogg'
    pcm = subprocess.run(['ffmpeg', '-v', 'error', '-i', str(src), '-ac', '1', '-ar', str(RATE), '-f', 's16le', '-'], capture_output=True, check=True).stdout
    x = np.frombuffer(pcm, '<i2').astype(np.float64)
    x = x / max(1.0, np.abs(x).max()) * 29000
    return subprocess.run(['ffmpeg', '-v', 'error', '-f', 's16le', '-ar', str(RATE), '-ac', '1', '-i', '-', '-f', 'mulaw', '-'],
                          input=x.astype('<i2').tobytes(), capture_output=True, check=True).stdout

def main():
    fetch_all()
    species = {n: json.loads((CACHE / f'api/s{n}.json').read_text()) for n in range(1, COUNT + 1)}
    names = {n: ascii_(english(s['names'], 'name')) for n, s in species.items()}
    chart = type_chart(); index = []; parts = []; icons = b''.join(icon(n) for n in range(1, COUNT + 1))
    for n in range(1, COUNT + 1):
        p = json.loads((CACHE / f'api/p{n}.json').read_text()); s = species[n]
        chain = json.loads((CACHE / ('api/c' + s['evolution_chain']['url'].rstrip('/').split('/')[-1] + '.json')).read_text())
        flavor = next((f['flavor_text'] for f in s['flavor_text_entries'] if f['language']['name'] == 'en' and f['version']['name'] == 'red'), '') \
            or next((f['flavor_text'] for f in s['flavor_text_entries'] if f['language']['name'] == 'en'), '')
        flavor = re.sub(r'\s+', ' ', ascii_(flavor.replace('\f', ' '))).strip()
        flavor = re.sub(r'POK.?MON', 'Pokemon', flavor)
        inches = round(p['height'] * 3.937); pounds = p['weight'] / 4.536
        types = [t['type']['name'].upper() for t in sorted(red_blue_types(p), key=lambda t: t['slot'])]
        weak, strong = matchups(types, chart); stages = chain_stages(chain)
        card = {'n': n, 'name': names[n], 'genus': ascii_(english(s['genera'], 'genus')), 'types': types,
                'ht': f'{inches // 12}\'{inches % 12:02d}"', 'wt': f'{pounds:.1f} LB',
                'stats': [st['base_stat'] for st in p['stats']], 'flavor': flavor, 'evo': evolutions(chain, names),
                'weak': weak, 'strong': strong, 'catch': s['capture_rate'], 'catchWord': catch_word(s['capture_rate']),
                'legend': 'MYTHICAL' if s['is_mythical'] else 'LEGENDARY' if s['is_legendary'] else '',
                'find': where(n, stages, names), 'chain': stages if len(stages) > 1 else []}
        parts.append([json.dumps(card, separators=(',', ':')).encode(), plate(n, f'Official artwork{chr(31)}{chr(31)}{names[n]}'), mulaw(n)])
        index.append([n, names[n]])
    head = b'DEX1' + struct.pack('<H', len(parts)); at = len(head) + len(parts) * 24; table = b''; body = b''
    for card_img_cry in parts:
        for data in card_img_cry: table += struct.pack('<II', at, len(data)); at += len(data); body += data
    for old in OUT.iterdir(): old.unlink()
    (OUT / 'dex.bin').write_bytes(head + table + body)
    (OUT / 'icons.bin').write_bytes(b'ICN1' + struct.pack('<HB', COUNT, ICON) + icons)
    (OUT / 'index.json').write_text(json.dumps(index, separators=(',', ':')))
    print(f'Pokedex: {len(index)} Pokemon, {at:,} bytes in {OUT.relative_to(ROOT)} ({"legacy" if LEGACY else "latest"} cries)')

if __name__ == '__main__':
    main()

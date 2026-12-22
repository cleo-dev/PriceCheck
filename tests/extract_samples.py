"""Copies the sample item texts of Exiled Exchange 2's own parser tests (MIT) into tests/items/.

    python tests/extract_samples.py <Exiled-Exchange-2 folder>
"""
import re
import sys
from pathlib import Path

source = (Path(sys.argv[1]) / 'renderer/specs/Parser/items.ts').read_text(encoding='utf-8')
out = Path(__file__).parent / 'items'
out.mkdir(exist_ok=True)
for name, text in re.findall(r'export const (\w+) = new TestItem\(`(.*?)`\)', source, re.S):
    (out / f'{name}.txt').write_text(text, encoding='utf-8', newline='\n')

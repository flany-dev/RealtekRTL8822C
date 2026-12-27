"""Output locations for standalone and repository builds."""
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMBINED = os.environ.get('RTW_SKYWALK_LAYOUT') == 'combined'
BUILD = (ROOT.parent if COMBINED else ROOT) / 'build'

# The integrated tree and standalone archive use the same two project sources.
CRYPTO = ('include/RtwWpaCrypto.hpp', 'src/RtwWpaCrypto.cpp')

def source_path(name):
    path = ROOT / name
    if name in CRYPTO and not path.exists():
        return ROOT.parent / name
    return path

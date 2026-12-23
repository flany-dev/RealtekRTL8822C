"""Output locations for standalone and repository builds."""
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMBINED = os.environ.get('RTW_SKYWALK_LAYOUT') == 'combined'
BUILD = (ROOT.parent if COMBINED else ROOT) / 'build'

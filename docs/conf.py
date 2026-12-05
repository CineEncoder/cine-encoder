from pathlib import Path
import re

project = 'Cine Encoder'
author = 'Oleg Kozhukharenko'
copyright = '2020-2026, Oleg Kozhukharenko'

header = (Path(__file__).resolve().parents[1] / 'app' / 'about.h').read_text(encoding='utf-8')
release = re.search(r'^#define CINE_ENCODER_VERSION "([^"]+)"', header, re.MULTILINE)[1]
master_doc = 'index'
exclude_patterns = ['_build', 'Thumbs.db', '.DS_Store']
html_theme = 'bizstyle'
html_static_path = ['_static']
html_css_files = ['theme_overrides.css']

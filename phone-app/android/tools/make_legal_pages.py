"""Turns the app's privacy policy and terms (app/src/main/res/raw/*.txt) into web pages.

Google Play asks for the privacy policy at a public web address. Put the pages from
phone-app/legal/ on any web host, for example GitHub Pages, and give Play the address
of privacy.html. Run from phone-app/android:

    python3 tools/make_legal_pages.py
"""
import html
import os

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RAW = os.path.join(HERE, 'app', 'src', 'main', 'res', 'raw')
OUT = os.path.join(os.path.dirname(HERE), 'legal')

PAGES = [('privacy', 'Privacy policy'), ('terms', 'Terms of service')]

STYLE = """
:root { color-scheme: light dark; --bg:#ffffff; --text:#16171a; --muted:#5b616c; --line:#e4e6ea; --accent:#e0641f; }
@media (prefers-color-scheme: dark) { :root { --bg:#0b0b0c; --text:#f2f3f5; --muted:#a2a7b0; --line:#2a2c31; --accent:#f7782f; } }
* { box-sizing: border-box; }
body { margin:0; background:var(--bg); color:var(--text); font:16px/1.6 -apple-system, "Segoe UI", Roboto, Inter, Arial, sans-serif; }
main { max-width: 720px; margin: 0 auto; padding: 48px 24px 64px; }
.app { color: var(--accent); font-weight: 600; font-size: 14px; letter-spacing: .02em; }
h1 { font-size: 32px; line-height: 1.2; margin: 6px 0 4px; }
h2 { font-size: 19px; margin: 32px 0 6px; }
p, li { color: var(--muted); }
ul { padding-left: 20px; margin: 8px 0; }
li { margin: 6px 0; }
nav { margin-top: 40px; padding-top: 20px; border-top: 1px solid var(--line); font-size: 14px; }
nav a { color: var(--accent); text-decoration: none; margin-right: 16px; }
"""


def render(name, title):
    with open(os.path.join(RAW, name + '.txt'), encoding='utf-8') as f:
        lines = [l.strip() for l in f.read().splitlines()]
    body, in_list = [], False
    for line in lines:
        if line.startswith('- '):
            if not in_list:
                body.append('<ul>')
                in_list = True
            body.append('<li>' + html.escape(line[2:]) + '</li>')
            continue
        if in_list:
            body.append('</ul>')
            in_list = False
        if line.startswith('# '):
            body.append('<h2>' + html.escape(line[2:]) + '</h2>')
        elif line:
            body.append('<p>' + html.escape(line) + '</p>')
    if in_list:
        body.append('</ul>')
    links = ' '.join(f'<a href="{n}.html">{t}</a>' for n, t in PAGES)
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Clarus Mic {title.lower()}</title>
<style>{STYLE}</style>
</head>
<body>
<main>
<div class="app">Clarus Mic</div>
<h1>{title}</h1>
{chr(10).join(body)}
<nav>{links}</nav>
</main>
</body>
</html>
"""


def main():
    os.makedirs(OUT, exist_ok=True)
    for name, title in PAGES:
        with open(os.path.join(OUT, name + '.html'), 'w', encoding='utf-8') as f:
            f.write(render(name, title))
    print('pages written to', OUT)


if __name__ == '__main__':
    main()

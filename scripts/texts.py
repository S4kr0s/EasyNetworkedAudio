#!/usr/bin/env python3
"""Every text the Mac and the Windows app show must exist in German. Lists what is missing or no longer used; fails if anything is."""
import pathlib, re, sys
root = pathlib.Path(__file__).resolve().parent.parent
code = "\n".join(p.read_text() for d in ("app/Studio", "app/Core") for p in sorted((root / d).glob("*.swift")) if p.name not in ("Bench.swift", "Pictures.swift"))
text = r'"((?:[^"\\]|\\.)*)"'
used = set(re.findall(r'\b(?:tr|L)\(' + text, code))
used |= set(re.findall(r'\b(?:Text|Button|Toggle|Section|Picker|Label|TextField|Menu|DashboardCard|section|hint|Slider)\((?:isOn: [^)]*\) \{ )?' + text, code))
used |= {b for a, b in re.findall(r'hint\([^"\n]*\? ' + text + ' : ' + text, code)} | {a for a, b in re.findall(r'hint\([^"\n]*\? ' + text + ' : ' + text, code)}
used = {re.sub(r'\\\((?:[^()]|\([^()]*\))*\)', '%@', k).replace("\\u{2019}", "\u2019") for k in used}
# Numbers in SwiftUI texts become %lld, not %@.
used = {re.sub(r'^(Input|Channels) %@( \+ %@)?$', lambda m: m[0].replace("%@", "%lld"), k) for k in used if re.search("[A-Za-z]{2}", k) and k not in ("EasyNetworkedAudio", "Easy Network Mic")}
# Windows: Tr() in C#, and the whole sentences that ena.dll reports as an error.
windows = root / "app/Windows"
used |= set(re.findall(r'\bTr\(' + text, "\n".join(p.read_text() for p in sorted((windows / "App").glob("*.cs")) if p.name != "Pictures.cs")))
used |= set(re.findall(r'"([A-Z][^"\\%{}]*[a-z] [^"\\%{}]*\.)"', "\n".join(p.read_text() for p in sorted((windows / "Native/src").glob("*.cpp")))))
entries = dict(re.findall(r'^"((?:[^"\\]|\\.)*)" = "((?:[^"\\]|\\.)*)";', (root / "app/Resources/de.lproj/Localizable.strings").read_text(), re.M))
missing, unused = sorted(used - set(entries)), sorted(set(entries) - used)
holes = [k for k, v in entries.items() if sorted(re.findall(r'%[\d.$]*(?:l*[df@])', k)) != sorted(re.sub(r'\d\$', '', x) for x in re.findall(r'%[\d.$]*(?:l*[df@])', v))]
for title, keys in (("missing in German", missing), ("not used any more", unused), ("placeholders differ", holes)):
    for k in keys: print(f"{title}: {k}")
sys.exit(1 if missing or unused or holes else 0)

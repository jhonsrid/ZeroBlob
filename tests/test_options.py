# Does OPTIONS.md say the same as the code about which options work?
import glob
import re

table = {}
for line in open("OPTIONS.md"):
    cells = [c.strip() for c in line.split(" | ")]
    if len(cells) == 3 and cells[1] in ("Yes", "Partly", "No", "n/a"):
        for name in re.findall(r"`([a-zA-Z_0-9]+)`", cells[0]):
            assert name not in table, f"{name} is there twice"
            table[name] = cells[1]
code = set()
for path in glob.glob("src/vpu/*.c"):
    text = open(path).read()
    code |= set(re.findall(r'(?:config_(?:number|text|each)|mhz_option)\("([a-z_0-9]+)"', text))
works = {name for name, how in table.items() if how in ("Yes", "Partly")}
elsewhere = {"dtoverlay", "dtparam", "include"}     # not read by name in the same way
assert code <= works, f"these work, but OPTIONS.md doesn't say so: {sorted(code - works)}"
assert works <= code | elsewhere, f"nothing reads these: {sorted(works - code - elsewhere)}"
print(f"options: {len(table)} in OPTIONS.md, and the {len(works)} that work are right")

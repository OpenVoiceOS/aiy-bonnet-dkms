"""Compare the tables in the pages with the source files. Standard library only."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
errors = []
compared = 0


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


DRIVER = read("driver/aiy-patterns.c")


def check(what, documented, in_code):
    global compared
    compared += 1
    if documented != in_code:
        errors.append(f"{what}:\n  page: {documented}\n  code: {in_code}")


def block(start):
    """The body of the C initializer or function that begins with `start`."""
    return DRIVER.split(start, 1)[1].split("\n}", 1)[0]


def table(page, *header):
    """Rows of the table whose header starts with `header`, without backticks."""
    lines = read(page).splitlines()
    for i, line in enumerate(lines):
        cells = [c.strip().replace("`", "") for c in line.strip("|").split("|")]
        if line.startswith("|") and cells[:len(header)] == list(header):
            rows = []
            for row in lines[i + 2:]:
                if not row.startswith("|"):
                    break
                rows.append([c.strip().replace("`", "") for c in row.strip("|").split("|")])
            return rows
    errors.append(f"{page}: no table {header}")
    return []


def patterns():
    code = [(n, "yes" if a == "true" else "no") for n, a in
            re.findall(r'\{ "([a-z-]+)", render_\w+, (true|false) \}', DRIVER)]
    rows = table("docs/patterns.md", "Pattern", "Animated")
    check("patterns", [(r[0], r[1]) for r in rows], code)


def sounds():
    code = [(n, a) for n, a in re.findall(r'\{ "([a-z]+)", tone_\w+, (true|false) \}', DRIVER)]
    code = [(n, "—" if n == "off" else "yes" if a == "true" else "no") for n, a in code]
    rows = table("docs/buzzer.md", "Sound", "Repeats")
    check("sounds", [(r[0], r[1]) for r in rows], code)


def sysfs_files():
    code = {n: "read" if kind == "RO" else "read, write"
            for kind, n in re.findall(r"static DEVICE_ATTR_(RO|RW)\((\w+)\);", DRIVER)}
    code.update({n: "read, write" for n in re.findall(r"static DEVICE_ATTR\((\w+), 0640", DRIVER)})
    documented = {}
    for page in ("docs/patterns.md", "docs/buzzer.md"):
        lines = read(page)
        for name, access in re.findall(r"^\| `(\w+)` \| (read, write|read) \|", lines, re.M):
            documented[name] = access
    # say and stage have their own page instead of a row
    check("say page", "mode 0640" in read("docs/say.md"), True)
    check("stage page", "platform/aiy-patterns/stage" in read("docs/boot.md"), True)
    check("sysfs files", documented, {k: v for k, v in code.items() if k not in ("say", "stage")})
    rule = read("driver/90-aiy.rules").split("/bin/chmod g+w %S", 1)[1]
    writable = set(re.findall(r"(?:%S)?%p/(\w+)", "%S" + rule))
    check("udev writable files", writable,
          {k for k, v in code.items() if v == "read, write" and k != "stage"})


def c_value(name):
    if re.search(rf"module_param_cb\({name},", DRIVER):
        names = {"midi_mode": "midi_note_modes", "midi_led": "midi_led_modes"}[name]
        return re.search(rf"{names}\[\] = \{{ \"(\w+)\"", DRIVER).group(1)
    m = re.search(rf"^static (?:bool|uint|int|unsigned int|char \*){{1}} ?\*?{name}(?: = ([^;]+))?;",
                  DRIVER, re.M)
    value = (m.group(1) or "0").split(";")[0].strip().strip('"')
    return {"true": "1", "false": "0"}.get(value, value)


def module_options():
    params = dict(re.findall(r"^module_param\((\w+), \w+, (0\d+)\);", DRIVER, re.M))
    params.update(re.findall(r"^module_param_cb\((\w+), &\w+, NULL, (0\d+)\);", DRIVER, re.M))
    led = table("docs/patterns.md", "Option", "Default")
    buzzer = table("docs/buzzer.md", "Option", "Values", "Default", "Run time")
    documented = {r[0]: r[1] for r in led}
    documented.update({r[0]: r[2] for r in buzzer})
    check("module options and defaults", documented, {n: c_value(n) for n in params})
    check("run-time options", {r[0]: r[3] for r in buzzer},
          {r[0]: "yes" if params.get(r[0]) == "0644" else "no" for r in buzzer})
    lo, hi, default = (re.search(rf"define PERIOD_{k}_MS\s+(\d+)", DRIVER).group(1)
                       for k in ("MIN", "MAX", "DEFAULT"))
    sound = re.search(r"define SOUND_PERIOD_DEFAULT_MS\s+(\d+)", DRIVER).group(1)
    for page, name, want in (("docs/patterns.md", "pattern_period_ms", default),
                             ("docs/patterns.md", "front_period_ms", default),
                             ("docs/buzzer.md", "sound_period_ms", sound)):
        row = re.search(rf"^\| `{name}` \| read, write \| (.+?) \| (.+?) \|", read(page), re.M)
        check(name, row and row.groups(), (f"{lo} to {hi}", want))
    # probe sets a pattern only with boot_animation
    probe = re.search(r"if \(boot_animation\) \{[^}]*?p->pattern = PAT_(\w+);", DRIVER).group(1).lower()
    row = re.search(r"^\| `pattern` \| read, write \| .+? \| (.+?) \|", read("docs/patterns.md"), re.M)
    check("pattern at driver load", row and row.group(1).replace("`", ""),
          f"{probe}, or off with boot_animation=0" if c_value("boot_animation") == "1" else "off")


def controls():
    code = re.findall(r'AIY_CTL\("([^"]+)"', DRIVER)
    check("mixer controls", [r[0] for r in table("docs/buzzer.md", "Control", "Values")], code)


def stages():
    code = [(n, p.lower(), c[2:], v, ms) for n, p, c, v, ms in re.findall(
        r'\{ "([a-z-]+)", PAT_(\w+), (0x\w+), 0x\w+, (\d+), (\d+)', block("} stages[] = {"))]
    rows = table("docs/boot.md", "Stage", "Written by")
    check("boot stages", [(r[0], r[2], r[3], r[4], r[5]) for r in rows], code)


def drums():
    body = block("static void aiy_midi_drum_start(")
    code = {}
    for labels, rest in re.findall(r"((?:case \d+:\s*)+)\s*ms = (\d+)", body):
        code[tuple(int(n) for n in re.findall(r"\d+", labels))] = int(rest)
    code["other"] = int(re.search(r"int ms = (\d+)", body).group(1))
    documented = {}
    for notes, effect in table("docs/buzzer.md", "Note", "Effect"):
        ms = int(re.findall(r"(\d+) ms", effect)[-1])
        key = "other" if notes == "other notes" else tuple(
            int(n) for n in re.findall(r"\d+", notes.split("(")[0]))
        documented[key] = ms
    check("drum notes and lengths", documented, code)


def speech():
    rows = table("docs/say.md", "Letters", "Sound")
    letters = [r[0] for r in rows]
    vowels = re.search(r'say_vowels\[\] = "(\w+)"', DRIVER).group(1)
    hiss, click = re.findall(r'strchr\("(\w+)", c\)', DRIVER)
    check("speech vowels", letters[0], f"A run of {' '.join(vowels)}")
    check("speech hiss letters", letters[1], f"{' '.join(hiss)}, and sh")
    check("speech click letters", letters[2], " ".join(click))
    check("speech hum letters", set(letters[3].split()),
          set("abcdefghijklmnopqrstuvwxyz") - set(vowels + hiss + click))
    hz = re.search(r"say_vowel_hz\[\] = \{ ([\d, ]+) \}", DRIVER).group(1).split(", ")
    check("speech vowel pitches", dict(re.findall(r"`([aeiouy])` (\d+) Hz", read("docs/say.md"))),
          dict(zip(vowels, hz)))
    gaps = [ms for ms in re.findall(r"say_gap\(s, (\d+)\);", DRIVER)][:3]
    marks = table("docs/say.md", "Mark", "Effect")
    check("speech pauses", [re.search(r"(\d+) ms", r[1]).group(1) for r in marks[:3]], gaps)


def install():
    sh = read("install.sh")
    overlays = re.search(r'^OVERLAYS="([^"]+)"', sh, re.M).group(1).split()
    check("overlays", [r[0] for r in table("docs/install.md", "Overlay", "Devices")], overlays)
    firmware = re.search(r'^FIRMWARE="([^"]+)"', sh, re.M).group(1).split()
    check("firmware files", [r[0] for r in table("docs/install.md", "File", "Used by")], firmware)
    modules = re.findall(r'^BUILT_MODULE_NAME\[\d+\]="([\w-]+)"', read("driver/dkms.conf"), re.M)
    check("modules", [r[0] for r in table("README.md", "Module", "Function")], modules)


def pins():
    overlays = "".join(p.read_text() for p in sorted((ROOT / "overlays").glob("*.dts")))
    rows = {r[0]: " ".join(r[1:]) for r in table("docs/pins.md", "Function", "Connection")}
    button = re.search(r"gpios = <&gpio (\d+) 1>", overlays).group(1)
    buzzer = re.search(r"gpios = <&gpio (\d+) 0>;\s*#pwm-cells", overlays).group(1)
    check("button pin", re.findall(r"GPIO(\d+)", rows["Button"]), [button])
    check("buzzer pin", re.findall(r"GPIO(\d+)", rows["Buzzer"]), [buzzer])
    vision = re.findall(r"<&gpio (\d+) 0>", overlays.split("vision-gpios =")[1].split(";")[0])
    cs = re.search(r"brcm,pins = <[\d ]+ (\d+)>;", overlays).group(1)
    check("vision pins", set(re.findall(r"GPIO(\d+)", rows["Vision processor"])), {*vision, cs})
    check("LED controller address", "0x" + re.search(r"ktd2026@(\w+)", overlays).group(1) in rows["Button LED, red"], True)
    check("MCU address", "0x" + re.search(r"aiy-io-i2c@(\w+)", overlays).group(1) in rows["Bonnet MCU"], True)
    names = re.findall(r'"(ktd202x:led\d)",\n', read("driver/leds-ktd202x.c"))
    check("LED class devices", re.findall(r"ktd202x:led\d", " ".join(rows.values())), names)


def examples():
    names = {"pattern": set(re.findall(r'\{ "([a-z-]+)", render_', DRIVER)),
             "sound": set(re.findall(r'\{ "([a-z]+)", tone_', DRIVER))}
    for page in ("README.md", *(f"docs/{p.name}" for p in sorted((ROOT / "docs").glob("*.md")))):
        for value, attr in re.findall(r"^echo (\S+) > \$D/(pattern|sound)$", read(page), re.M):
            check(f"{page}: echo {value} > {attr}", value in names[attr], True)


def index():
    pages = {p.name for p in (ROOT / "docs").glob("*.md")} - {"index.md"}
    check("index pages", set(re.findall(r"\]\((\w+\.md)\)", read("docs/index.md"))), pages)
    check("README pages", set(re.findall(r"\]\(docs/(\w+\.md)\)", read("README.md"))), pages)


for part in (patterns, sounds, sysfs_files, module_options, controls, stages, drums, speech,
             install, pins, examples, index):
    part()
for error in errors:
    print(error)
print(f"compared: {compared}, differences: {len(errors)}")
raise SystemExit(1 if errors else 0)

# Embeds webui/cube.html into the firmware as a C raw string literal.
# Runs as a PlatformIO pre-build script (see extra_scripts in platformio.ini).
# The generated header lands in the build dir, so it is never committed.
import os

Import("env")

SRC = os.path.join(env.subst("$PROJECT_DIR"), "webui", "cube.html")
OUT_DIR = os.path.join(env.subst("$BUILD_DIR"), "generated")
OUT = os.path.join(OUT_DIR, "webui_html.h")


def generate():
    with open(SRC, "rb") as f:
        html = f.read()

    if b')WEBUI"' in html:
        raise SystemExit("embed_webui.py: cube.html contains the raw-string "
                         "delimiter )WEBUI\" - change the delimiter")

    header = (
        b"#pragma once\n"
        b"// Auto-generated from webui/cube.html by tools/embed_webui.py - do not edit\n"
        b'static const char WEBUI_HTML[] = R"WEBUI(' + html + b')WEBUI";\n'
    )

    # Only touch the file when the content changed, so unchanged HTML does not
    # trigger a rebuild of everything that includes it
    old = None
    if os.path.exists(OUT):
        with open(OUT, "rb") as f:
            old = f.read()
    if old != header:
        os.makedirs(OUT_DIR, exist_ok=True)
        with open(OUT, "wb") as f:
            f.write(header)
        print("embed_webui.py: embedded webui/cube.html (%d bytes)" % len(html))


generate()
env.Append(CPPPATH=[OUT_DIR])

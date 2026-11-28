# PlatformIO post-script for the esp32-ota environment:
# takes SECRET_OTA_PASS from include/secrets.h and passes it to espota as --auth,
# so the password lives in one git-ignored place only.
# An environment variable CO2_OTA_PASS, if set, takes precedence.
import os
import re

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

password = os.environ.get("CO2_OTA_PASS", "")
if not password:
    path = os.path.join(env.subst("$PROJECT_DIR"), "include", "secrets.h")  # noqa: F821
    try:
        with open(path, encoding="utf-8") as f:
            m = re.search(r'#define\s+SECRET_OTA_PASS\s+"([^"]*)"', f.read())
            if m:
                password = m.group(1)
    except OSError:
        pass

if password:
    # SCons expands "$NAME" in command lines: escape "$" so passwords containing it survive
    env.Append(UPLOADERFLAGS=["--auth=" + password.replace("$", "$$")])  # noqa: F821
else:
    print("ota_auth.py: no OTA password (include/secrets.h or CO2_OTA_PASS); upload will be rejected")

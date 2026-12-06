# PlatformIO extra script for [env:gateway_ota]: reads OTA_PASSWORD from the git-ignored
# include/secrets.h and passes it to espota as --auth=..., so the password lives in one
# place and never in platformio.ini. "post:" because the platform's own builder sets the
# espota flags first; we append to them.
import os
import re

Import("env")  # noqa: F821 (provided by PlatformIO)

secrets = os.path.join(env.subst("$PROJECT_DIR"), "include", "secrets.h")
password = None
try:
    with open(secrets, encoding="utf-8") as f:
        m = re.search(r'^\s*#define\s+OTA_PASSWORD\s+"([^"]*)"', f.read(), re.M)
        if m:
            password = m.group(1)
except OSError:
    pass

if password:
    env.Append(UPLOADERFLAGS=["--auth=" + password])
else:
    print("ota_auth.py: no OTA_PASSWORD in include/secrets.h - the gateway will refuse the upload")

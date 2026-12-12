# PlatformIO pre-build hook: regenerate include/web_index.h from web/index.html
Import("env")
import os, subprocess
subprocess.check_call([env.subst("$PYTHONEXE"), os.path.join(env.subst("$PROJECT_DIR"), "tools", "genweb.py")])

# Switches BNM from its placeholder hooks to Dobby.
import pathlib, re
p = pathlib.Path("BNM/include/BNM/UserSettings/GlobalSettings.hpp")
s = p.read_text()
s, a = re.subn(r"// Dobby\n/\*\n(.*?)\n\*/", r"// Dobby\n\1", s, flags=re.S)
s, b = re.subn(r"// Dummy\n.*?(?=#include <dlfcn.h>)", "", s, flags=re.S)
assert a == 1 and b == 1, "BNM settings layout changed"
p.write_text(s)

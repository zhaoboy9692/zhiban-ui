import os, sys
cwd = os.getcwd()
if cwd and cwd not in sys.path:
    sys.path.insert(0, cwd)
if sys.argv and sys.argv[0]:
    sdir = os.path.dirname(os.path.abspath(sys.argv[0]))
    if sdir and sdir not in sys.path:
        sys.path.insert(0, sdir)

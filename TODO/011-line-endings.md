# 011 — Mixed CRLF/LF line endings

**Area:** repo · **Priority:** low

Some files use CRLF (Windows) and others use LF, including files in `linux/` (e.g. `linux/userside/audio.cpp`). This creates noisy diffs.

## Proposed fix
Add a `.gitattributes`:
```
* text=auto eol=lf
*.rc   text eol=crlf
*.ico  binary
```
Then run `git add --renormalize .` in its own commit.

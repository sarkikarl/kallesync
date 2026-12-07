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

## Done
- `.gitattributes` as proposed: `* text=auto eol=lf`, `*.rc text eol=crlf`, `*.ico binary`. Git now stores every text file with LF and checks it out with LF on every platform, so a Windows clone or a Windows build from a share sees the same files.
- The 24 files that were stored with CRLF are now LF: 8 in `linux/`, the 4 UDP files in `shared/` and 12 in `windows/`. `git diff --ignore-cr-at-eol` shows no change in any of them, so only line endings changed.
- `windows/Kallesync.rc` was already stored with LF and stays that way. It is checked out with CRLF, which Visual Studio's resource editor writes.
- Checked: no file has mixed endings or a BOM. The only raw string literals in the converted files are the two HLSL shaders in `windows/Kallesync.cpp`, and MSVC already read their CRLF as one newline, so the shader text doesn't change. The Linux build and all tests pass, and the viewer type-checks against the MinGW headers.

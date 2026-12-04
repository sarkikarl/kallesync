# TODO / Issues

One file per issue. When the repo is on GitHub, each file can be pasted into a GitHub Issue.
Filename format: `NNN-short-name.md`. When an issue is done, delete the file or move it to `done/`.

| # | Issue | Area | Priority |
|---|---|---|---|
| 001 | [Hard-coded IP addresses, ports and resolution](001-hardcoded-ip-addresses.md) | both | high |
| 002 | [systemd service has a hard-coded personal path](002-systemd-service-hardcoded-path.md) | linux | high |
| 003 | [Move duplicated code into shared/](003-deduplicate-shared-code.md) | both | medium |
| 004 | [crypto/ exists twice (root + linux/crypto)](004-crypto-folder-duplicated.md) | both | medium |
| 005 | [Replace compile.sh / .vcxproj with CMake](005-cmake-build.md) | build | medium |
| 006 | [Clean shutdown on SIGTERM (systemctl stop)](006-sigterm-shutdown.md) | linux | medium |
| 007 | [auth.key is unsalted SHA-256 of the password](007-auth-key-weak-kdf.md) | security | medium |
| 008 | [Windows project cleanup](008-windows-project-cleanup.md) | windows | low |
| 009 | [Remove dead files and scratch notes](009-cleanup-dead-files.md) | both | low |
| 010 | [Add tests](010-add-tests.md) | both | low |
| 011 | [Mixed CRLF/LF line endings](011-line-endings.md) | repo | low |

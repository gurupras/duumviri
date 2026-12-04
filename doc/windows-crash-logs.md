# Reading a Windows crash log

The released `duumviri.exe` carries no debug information. The build that made it keeps that apart, in the
`symbols-windows-x64` artifact of its run on GitHub Actions:

- `duumviri.exe.debug`: the debug information
- `SHA256SUMS`: the fingerprint of the `duumviri.exe` it belongs to

GitHub deletes artifacts after 90 days at most, so download this one when making a release and keep it.
Building the same source again does not promise the same program, so another build's file will not do.

## Finding the right file

The fingerprint in the artifact must be the one the release lists for `duumviri.exe` in its own
`SHA256SUMS`. The crash log, `augustus-log.txt`, starts with the version and code of the copy that wrote it.

## Decoding

Each line of the stack trace ends with `offset 0x...`: the place within the program or DLL named on that
line. Only the lines naming `duumviri.exe` can be looked up in this file.

Take the address the program is meant to load at:

    objdump -p duumviri.exe.debug | grep ImageBase

Add the offset to it, and look the sum up:

    addr2line -f -i -p -e duumviri.exe.debug 0x<ImageBase + offset>

This prints the function, source file and line, along with any functions inlined there. `objdump` and
`addr2line` come with MinGW-w64 on Windows and with binutils on Linux. For every frame after the first,
the offset is where the function returns to, so subtract 1 to get the line that made the call.

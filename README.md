# Duumviri

Duumviri adds two-player co-op to Caesar III: you and another player govern the same city at the
same time. It is a fork of [Augustus](https://github.com/Keriew/augustus), which is a fork of
[Julius](https://github.com/bvschaik/julius), and is not affiliated with either project or with the
owners of Caesar III.

- Website: <https://gurupras.github.io/duumviri-site>
- Downloads (Linux, macOS, Windows): [releases](https://github.com/gurupras/duumviri/releases)
- Play server, for play over the internet:
  [duumviri-server](https://github.com/gurupras/duumviri-server)

This is an early version. You need your own copy of Caesar III, and both players need the same
release of Duumviri.

Each download is a single file:

- Windows: `duumviri.exe`. Save it in any folder and run it. It unpacks the files it carries into
  `%LOCALAPPDATA%\Duumviri`.
- Linux: `Duumviri.AppImage`. Make it executable first (`chmod +x Duumviri.AppImage`).
- macOS: `Duumviri.dmg`.

The maps that come with Duumviri are added to your own maps and saved games when the main menu
first opens. A file of yours with the same name is left as it is. The [manual](res/manual) is in
this repository, and the licence is [LICENSE.txt](LICENSE.txt). If the Windows program crashes, see
[reading its crash log](doc/windows-crash-logs.md).

## Playing together

Choose **Play together** in the main menu. One player hosts; the other joins.

To play over the internet, the host gets a 7-character code and the other player types it in. This
needs a play server (`duumviri-server`, version 0.1.1 or later) run by someone you trust. Both players enter its name under
**Network settings**, and the host also needs its password. The two games check the code with each
other and encrypt everything they send.

You can also join by address. The host listens on TCP port 7733 and the other player types the
host's address. There is no password or encryption, so anyone who can reach that port can join.
Use it on a home network or a VPN such as Tailscale, and do not forward the port on your router.

The design is described in [doc/coop-design.md](doc/coop-design.md).

---

# Augustus

The rest of this page is from the Augustus README.

Augustus is a fork of the Julius project that intends to incorporate gameplay changes.
=======
The aim of this project is to provide enhanced, customizable gameplay to Caesar 3 using project Julius UI enhancements.

Augustus is able to load Caesar 3 and Julius saves, however saves made with Augustus **will not work** outside Augustus.

Gameplay enhancements include:
- Roadblocks
- Market special orders
- Global labour pool
- Partial warehouse storage
- Increased game limits
- Zoom controls
- And more!

Because of gameplay changes and additions, save files from Augustus are NOT compatible with Caesar 3 or Julius. Augustus is able to load Caesar 3 save files, but not the other way around. If you want vanilla experience with visual and UI improvements, or want to use save files in base Caesar 3, check [Julius](https://github.com/bvschaik/julius).

Augustus, like Julius, requires the original assets (graphics, sounds, etc) from Caesar 3 to run. Augustus optionally [supports the high-quality MP3 files](https://github.com/bvschaik/julius/wiki/MP3-Support) once provided on the Sierra website.

[![](doc/main-image.png)](https://github.com/user-attachments/assets/5027579d-4277-4b1f-9eca-297a04cb1c79)

## Running the game

First, download the game for your platform from the releases page.

Alternatively, you can build Augustus yourself. Check [Building Julius](doc/BUILDING.md)
for details.

Then you can either copy the game to the Caesar 3 folder, or run the game from an independent
folder, in which case the game will ask you to point to the Caesar 3 folder.

Note that you must have permission to write in the game data directory as the saves will be
stored there. Also, your game must be patched to 1.0.1.0 to use Augustus. If Augustus tells you that
you are missing it, you can [download the update here](https://github.com/bvschaik/julius/wiki/Patches).

See [Running Julius](https://github.com/bvschaik/julius/wiki/Running-Julius) for further instructions and startup options.

## Manual

Augustus changes are explained in detail in the comprehensive manual. Below you can find the links to the manual in a few language versions.

| Language | Manual |
|----------|--------|
|English   |[Download](https://github.com/Keriew/augustus/raw/master/res/manual/augustus_manual_en_4_0.pdf)|
|Chinese   |[Download](https://github.com/Keriew/augustus/raw/master/res/translated_manuals/augustus_manual_chinese_3.0.pdf)|
|French   |[Download](https://github.com/Keriew/augustus/raw/master/res/translated_manuals/augustus_manual_fr_4_0.pdf)|
|Polish   |[Download](https://github.com/Keriew/augustus/raw/master/res/translated_manuals/augustus_manual_polish_3.0.pdf)|
|Russian   |[Download](https://github.com/Keriew/augustus/raw/master/res/translated_manuals/augustus_manual_russian_3.0.pdf)|

## Bugs

See the list of [Bugs & idiosyncrasies](https://github.com/bvschaik/julius/wiki/Caesar-3-bugs) to find out more about some known bugs.

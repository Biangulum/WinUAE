WinUAE Arm64 package (unofficial fork build)
============================================

This is an unofficial, personal build of WinUAE by Toni Wilen for Windows 11
on Arm64, made from the fork at https://github.com/Biangulum/WinUAE.
No support is provided. Please do not report problems with it to the
WinUAE author.

WinUAE is licensed under the GNU General Public License, version 2
(COPYING.txt). The complete source code of this build is the fork at the
commit named at the end of this file. Its deps-build\build-deps.ps1 fetches
the pinned sources of the third-party libraries below and builds them; the
PowerPC plugin is an unmodified prebuilt release, with its sources named below.

Third-party components (licence texts in licenses\):

  portaudio_arm64.dll             PortAudio 19.7.0          MIT-style
  OpenAL32.dll                    OpenAL Soft 1.25.2        LGPL 2.1
                                  (with upstream fix 7f9c6de)
  plugins\CAPSImg_arm64.dll       SPS decoder library 5.1   SPS licence,
                                  (CAPSImg)                 non-commercial use only
  plugins\unrar_arm64.dll         UnRAR 7.3.1               UnRAR freeware licence
  plugins\FloppyBridge_arm64.dll  FloppyBridge 1.6.0.5      MPL 2.0 / GPL 2 or later
  plugins\qemu-uae_arm64.dll      QEMU-UAE 11.2.0-2         GPL 2
                                  (PowerPC plugin)
  linked into winuaearm64.exe     Lua 5.2.4, ENet 1.2       MIT

The other libraries linked into winuaearm64.exe come from upstream's
winuaeinclibs.zip, as in the official WinUAE builds.

Sources of plugins\qemu-uae_arm64.dll:

  Release  https://github.com/reinauer/uae-ppc-plugin/releases/tag/v11.2.0-2
  QEMU     https://download.qemu.org/qemu-11.2.0.tar.xz
  Patches and build script
           https://github.com/reinauer/uae-ppc-plugin/tree/bcd8be4fe396964574f4f87792a34ef438cafc4e

It also contains GLib 2.90.3 (https://download.gnome.org/sources/glib/2.90/),
libintl from GNU gettext 1.0 and GNU libiconv 1.19.1
(https://ftp.gnu.org/gnu/), all LGPL 2.1 or later, and zlib 1.4
(https://zlib.net/), as packaged by MSYS2 (https://packages.msys2.org/).


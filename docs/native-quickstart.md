# Burnout 3 on OneCart for RG28XX

This experimental release uses two microSD cards. You need a DDR4 RG28XX,
two spare cards (8 GB or larger recommended), a card reader, Docker with
Linux containers, Python 3.10 or newer, internet access and about 40 GB
of free workspace across your PC and Docker storage. The build was developed
on an x86-64 PC. Back up both cards first. Flashing erases the selected card.

## Make the game card

1. Download and extract `onecart-native-builder.zip`. Start Docker.
2. Keep your own uncompressed US PS2 Burnout 3: Takedown ISO outside the
   extracted folder. The supported disc is SLUS-21050, 2,867,822,592 bytes.
   CHD, other regions and modified discs have not been tested.
3. Open a terminal in the extracted directory containing `tools`. Run the
   command below with your ISO path. On Linux or macOS use `python3`.

       python tools/native-make.py "D:\Games\Burnout 3.iso"

   The first build downloads the pinned port sources and compiles the ARM64
   game and renderer in Docker. Allow time for a large C++ build. The disc
   stays local. The second container reads it through a read-only mount,
   checks the filesystem and compares the embedded ISO against the original.
   Keep the contents of `out` private. The builder reuses the local game
   archive on retry. Use a fresh extraction for a new release.
4. Flash `out/onecart-b3.img` to the **slot 2** card using an image writer
   such as balenaEtcher. Decline any prompt from Windows to format the
   resulting Linux card. Saves are stored in `onecart-b3/saves` on partition 3.

## Make the system card

1. Flash `onecart-native-rg28xx-slot1.img.xz` to the **slot 1** card.
   It includes the standard OneCart v0.3.6 RG28XX boot path and the native
   firmware. No model edits, USB maintenance commands or installation on
   the handheld are required.
2. Optionally copy your own GBA game to the root of the CART drive for
   fallback. Safely eject both cards.
3. With the handheld off, insert both cards and turn it on. Give the first
   movie time to load. Start skips movies. Audio starts muted. Volume Up
   enables sound. Wait for in-game saving to finish before holding Power
   for about two seconds to shut down.

Only use trusted slot 2 cartridges. Their programs run with system privileges.
Hold Menu during startup or start without slot 2 for the original OneCart.
Power off before changing cards. The native firmware has no suspend feature.
The race renderer can present 30 FPS while the simulation runs slowly.
Audio gaps and visual glitches are expected.

See [the cartridge layout and recovery instructions](native-cartridge.md)
and [hardware measurements](native-trial.md) for details. The USB installer
in those developer notes targets one specific lab card. Use the flashable
images above for regular installation.

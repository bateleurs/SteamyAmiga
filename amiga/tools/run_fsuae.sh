#!/bin/bash
# Runs SteamyAmiga on an emulated A1200 in FS-UAE: 68EC020, 2 MB Chip, 8 MB Fast, Kickstart 3.1,
# the emulator's own bsdsocket.library for the network (so no TCP/IP stack or network card is needed).
#
#   KICKSTART=/path/kick31.rom WORK=/path/workdir amiga/tools/run_fsuae.sh
#   (CPU=68020 FPU=68881 to add a maths coprocessor)
#
# WORK gets a hard disk folder (System:) with the program, AmiSSL from $AMISSL_OS3 (the unpacked
# AmiSSL-x-OS3.lha) if it is there, Workbench's maths libraries from $WORKBENCH, and a Startup-Sequence that starts SteamyAmiga.
set -e
here=$(cd "$(dirname "$0")/../.." && pwd)
: "${KICKSTART:?set KICKSTART to the Kickstart 3.1 A1200 ROM}"
: "${WORK:?set WORK to a folder for the emulated hard disk}"
hd="$WORK/hd"
mkdir -p "$hd/S" "$hd/C" "$hd/Libs" "$hd/SteamyAmiga" "$hd/Prefs/Env-Archive" "$hd/T"

cp "$here/build/SteamyAmiga" "$hd/SteamyAmiga/SteamyAmiga"
cp "$here/build/assign" "$hd/C/Assign"

if [ -n "$AMISSL_OS3" ] && [ -d "$AMISSL_OS3" ]; then
    # amisslmaster.library in LIBS:, the versioned amissl_v*.library for a 68020 in LIBS:AmiSSL/
    mkdir -p "$hd/Libs/AmiSSL"
    find "$AMISSL_OS3" -iname 'amisslmaster.library' -path '*AmigaOS3*' -exec cp {} "$hd/Libs/" \;
    find "$AMISSL_OS3" -iname 'amissl_v*.library' -path '*AmigaOS3*68020*' -exec cp {} "$hd/Libs/AmiSSL/" \;
    certs=$(find "$AMISSL_OS3" -type d -iname certs | head -1)
    [ -n "$certs" ] && mkdir -p "$hd/AmiSSL" && cp -r "$certs" "$hd/AmiSSL/"
fi

# Workbench's double-precision maths libraries, which AmiSSL needs, from $WORKBENCH (the files of
# the unpacked Workbench 3.1 disk) if it is there.
if [ -n "$WORKBENCH" ] && [ -d "$WORKBENCH" ]; then
    find "$WORKBENCH" -iname 'mathieeedoub*.library' -exec cp {} "$hd/Libs/" \;
fi

# No Workbench disks: the shell's built-in commands, and our own Assign.
printf '%s\n' \
    'C:Assign ENV: RAM:Env' \
    'C:Assign ENVARC: SYS:Prefs/Env-Archive' \
    'C:Assign T: SYS:T' \
    'C:Assign AmiSSL: SYS:AmiSSL' \
    'Stack 65536' \
    'SYS:SteamyAmiga/SteamyAmiga' \
    > "$hd/S/Startup-Sequence"

cat > "$WORK/a1200.fs-uae" <<EOF
[fs-uae]
amiga_model = A1200
cpu = ${CPU:-68EC020}
fpu = ${FPU:-0}
kickstart_file = $KICKSTART
chip_memory = 2048
fast_memory = 8192
hard_drive_0 = $hd
hard_drive_0_label = System
bsdsocket_library = 1
floppy_drive_0_sounds = off
window_width = 1280
window_height = 1024
zoom = full
screenshots_output_dir = $WORK/screenshots
base_dir = $WORK/fs-uae
EOF
mkdir -p "$WORK/screenshots" "$WORK/fs-uae"
exec fs-uae "$WORK/a1200.fs-uae"

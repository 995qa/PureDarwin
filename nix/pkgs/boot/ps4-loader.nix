# Copyright (c) 2026 The PureDarwin Project, SPDX-License-Identifier: MPL-2.0 OR BSD-2-Clause
# Freestanding PS4 loader ELF, sent to the console as a GoldHEN PayLoader ELF.
{ stdenv
, lib
, llvmPackages_21
}:

stdenv.mkDerivation {
  pname = "puredarwin-ps4-loader";
  version = "0.1";

  src = lib.cleanSourceWith {
    src = ../../../src/Boards/ps4/loader;
    filter = path: type:
      let base = baseNameOf path; in
      type == "directory" || builtins.elem base [ "loader.c" "stub.S" "entry.S" "ps4_loader.ld" ];
  };

  dontConfigure = true;
  dontFixup = true;

  buildPhase = ''
    runHook preBuild
    CLANG="${llvmPackages_21.clang-unwrapped}/bin/clang"
    LLD="${llvmPackages_21.lld}/bin/ld.lld"
    CFLAGS="--target=x86_64-linux-gnu -O2 -ffreestanding -fno-builtin -fno-stack-protector"
    CFLAGS="$CFLAGS -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-exceptions"
    CFLAGS="$CFLAGS -mgeneral-regs-only -mno-red-zone -mno-sse -mno-mmx -mno-80387"
    CFLAGS="$CFLAGS -fPIE -fvisibility=hidden"
    $CLANG $CFLAGS -c loader.c -o loader.o
    $CLANG --target=x86_64-linux-gnu -c stub.S -o stub.o
    $CLANG --target=x86_64-linux-gnu -c entry.S -o entry.o
    $LLD -pie -T ps4_loader.ld --no-dynamic-linker --no-relax -z notext \
      --gc-sections loader.o stub.o entry.o -o ps4_loader.elf
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out
    cp ps4_loader.elf $out/ps4_loader.elf
    runHook postInstall
  '';

  meta = with lib; {
    description = "PureDarwin PS4 GoldHEN PayLoader ELF";
    license = with licenses; [ mpl20 bsd2 ];
    platforms = platforms.unix;
  };
}

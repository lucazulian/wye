# Wye as a Nix package, built from this checkout. default.nix at the root calls it with
# nixpkgs; a nixpkgs-style caller can take it with callPackage. Adapted from a derivation
# a user wrote. release.nix builds a tag from GitHub with it.
{
  cmake,
  copyDesktopItems,
  dejavu_fonts,
  freetype,
  harfbuzz,
  lib,
  libGL,
  libicns,
  makeDesktopItem,
  ninja,
  openssl,
  pkg-config,
  rcodesign,
  sdl3,
  stdenv,
}:
let
  root = ../..;
  # The version CMakeLists.txt states, so the two cannot disagree.
  version = lib.pipe (root + "/CMakeLists.txt") [
    builtins.readFile
    (lib.splitString "\n")
    (map (builtins.match "project\\(wye VERSION ([0-9.]+) .*"))
    (lib.findFirst (m: m != null) (throw "no project(wye VERSION ...) in CMakeLists.txt"))
    builtins.head
  ];
in
stdenv.mkDerivation (finalAttrs: {
  pname = "wye";
  inherit version;

  # The checkout without what earlier builds left in it.
  src = lib.cleanSourceWith {
    src = lib.cleanSource root;
    filter =
      path: type:
      let
        rel = lib.removePrefix (toString root + "/") (toString path);
      in
      !(lib.elem rel [
        "build"
        "compile_commands.json"
        ".cache"
        "fuzz/corpus"
      ])
      && !(lib.hasPrefix "result" rel);
  };

  nativeBuildInputs = [
    cmake
    ninja
    pkg-config
  ]
  ++ lib.optionals stdenv.hostPlatform.isDarwin [
    libicns
    rcodesign
  ]
  ++ lib.optionals stdenv.hostPlatform.isLinux [
    copyDesktopItems
  ];

  buildInputs = [
    freetype
    harfbuzz
    openssl
    sdl3
  ]
  ++ lib.optionals stdenv.hostPlatform.isLinux [
    libGL
  ];

  # Wye looks for its default fonts at fixed paths under /usr/share/fonts, which NixOS does
  # not have: point the DejaVu ones at the package, so the editor starts with no font set.
  postPatch = lib.optionalString stdenv.hostPlatform.isLinux ''
    substituteInPlace src/app/main.c src/app/about.c \
      --replace-fail /usr/share/fonts/truetype/dejavu/ ${dejavu_fonts}/share/fonts/truetype/
  '';

  cmakeFlags = [
    (lib.cmakeFeature "WYE_APP" "ON")
    # Keeps CMakeLists.txt from asking Homebrew for openssl@3 where the build can see brew.
    (lib.cmakeFeature "OPENSSL_ROOT_DIR" "${lib.getDev openssl}")
  ];

  # Only the editor: the tests, fuzz targets, wye-relay and wye-host are not installed.
  ninjaFlags = [ "wye" ];

  desktopItems = lib.optionals stdenv.hostPlatform.isLinux [
    (makeDesktopItem {
      name = "wye";
      desktopName = "Wye";
      comment = finalAttrs.meta.description;
      exec = "wye %f";
      icon = "wye";
      categories = [
        "Development"
        "TextEditor"
      ];
      mimeTypes = [ "text/plain" ];
    })
  ];

  installPhase = ''
    runHook preInstall
  ''
  # The same bundle as `make app`, with png2icns in place of iconutil, which is not in nixpkgs.
  + lib.optionalString stdenv.hostPlatform.isDarwin ''
    app=$out/Applications/Wye.app
    mkdir -p $app/Contents/MacOS $app/Contents/Resources wye.iconset

    for s in 16 32 48 128 256 512 1024; do
      ./wye --write-icon wye.iconset/icon_''${s}.png $s
    done
    png2icns $app/Contents/Resources/wye.icns wye.iconset/*.png

    install -m755 wye $app/Contents/MacOS/wye

    install -m644 ../packaging/macos/Info.plist $app/Contents/Info.plist
    substituteInPlace $app/Contents/Info.plist \
      --replace-fail '<string>0.4</string>' '<string>${finalAttrs.version}</string>' \
      --replace-fail '<string>4</string>' '<string>${finalAttrs.version}</string>'

    mkdir -p $out/bin
    ln -s $app/Contents/MacOS/wye $out/bin/wye
  ''
  + lib.optionalString (!stdenv.hostPlatform.isDarwin) ''
    install -Dm755 wye $out/bin/wye

    for s in 16 32 48 64 128 256 512; do
      dir=$out/share/icons/hicolor/''${s}x''${s}/apps
      mkdir -p $dir
      ./wye --write-icon $dir/wye.png $s
    done
  ''
  + ''
    runHook postInstall
  '';

  # An ad-hoc signature of the whole bundle, as `make app` makes: one of the program alone
  # does not bind the Info.plist, and macOS then refuses the bundle's notifications.
  postFixup = lib.optionalString stdenv.hostPlatform.isDarwin ''
    rcodesign sign $out/Applications/Wye.app
  '';

  meta = {
    description = "Code editor written from scratch in C, with real-time collaboration";
    homepage = "https://github.com/lucazulian/wye";
    license = lib.licenses.gpl3Plus;
    maintainers = [ ];
    mainProgram = "wye";
    platforms = lib.platforms.darwin ++ lib.platforms.linux;
  };
})

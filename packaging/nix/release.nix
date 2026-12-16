# Wye as a Nix package, built from a release tag on GitHub instead of this checkout: the
# shape nixpkgs wants. Everything but the sources and the version comes from package.nix.
# A new release changes `version` and `hash`; `nix-build` with `hash = lib.fakeHash` prints
# the right one.
{
  callPackage,
  fetchFromGitHub,
}:
(callPackage ./package.nix { }).overrideAttrs (finalAttrs: _: {
  version = "0.9.3";

  src = fetchFromGitHub {
    owner = "lucazulian";
    repo = "wye";
    tag = "v${finalAttrs.version}";
    hash = "sha256-j6BYnb2XNVsEf68x4INWqLCpV4a6U+UL0CRW7VbgUw4=";
  };
})

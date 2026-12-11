# Builds Wye from this checkout: `nix-build` leaves it in ./result, `nix-env -if .` installs it.
# See "Nix" in documentation/building.md.
{
  pkgs ? import <nixpkgs> { },
}:
pkgs.callPackage ./packaging/nix/package.nix { }

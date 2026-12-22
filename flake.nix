{
  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixpkgs-unstable";

  outputs = { self, nixpkgs, ... }:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];
      forAllSystems = nixpkgs.lib.genAttrs systems;
    in
    {
      overlays.default = final: prev: {
        warpd = final.callPackage ./. { };
      };

      packages = forAllSystems (system: rec {
        warpd = nixpkgs.legacyPackages.${system}.callPackage ./. { };
        default = warpd;
      });
    };
}

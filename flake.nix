{
  description = "Small and simple face authentication for Linux";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.11";

  outputs = { self, nixpkgs }:
    let
      forSystems = function:
        nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ]
          (system: function nixpkgs.legacyPackages.${system});
    in
    {
      packages = forSystems (pkgs: rec {
        howdy-next = pkgs.callPackage ./packaging/nix/package.nix { };
        default = howdy-next;
      });
      devShells = forSystems (pkgs: {
        default = pkgs.mkShell {
          inputsFrom = [ self.packages.${pkgs.stdenv.hostPlatform.system}.default ];
          # Tools of the installed tests.
          packages = [ pkgs.diffutils pkgs.util-linux ];
        };
      });
      nixosModules.default = import ./packaging/nix/module.nix self;
      checks = forSystems (pkgs: {
        module = pkgs.testers.runNixOSTest (import ./packaging/nix/test.nix self);
      });
    };
}

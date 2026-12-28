{
  description = "Howdy Next facial-recognition authentication for Linux";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.11";

  outputs = { self, nixpkgs }:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];

      module = import ./nix/module.nix { inherit self nixpkgs; };
      perSystem = nixpkgs.lib.genAttrs systems (system:
        let
          pkgs = import nixpkgs { inherit system; };
          build = import ./nix/package.nix { inherit pkgs systems nixpkgs; };
          package = build.packages.howdy-next;
        in
        {
          inherit (build) packages;
          devShells.default = build.devShell;
          checks = {
            inherit package;
            module = module.check { inherit pkgs system package; };
          };
        });
    in
    {
      packages = builtins.mapAttrs (_: outputs: outputs.packages) perSystem;
      devShells = builtins.mapAttrs (_: outputs: outputs.devShells) perSystem;
      checks = builtins.mapAttrs (_: outputs: outputs.checks) perSystem;
      nixosModules.default = module.module;
    };
}

{
  description = "Howdy Next facial-recognition authentication for Linux";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-26.11";

  outputs = { self, nixpkgs }:
    let
      systems = [
        "x86_64-linux"
        "aarch64-linux"
      ];

      forAllSystems = function: nixpkgs.lib.genAttrs systems function;

      cmakeProjectVersionMatches = builtins.filter (match: match != null) (
        map
          (line: builtins.match
            "[[:space:]]*VERSION[[:space:]]+([0-9]+[.][0-9]+[.][0-9]+)[[:space:]]*"
            line)
          (builtins.filter builtins.isString (builtins.split "\n" (builtins.readFile ./CMakeLists.txt)))
      );
      howdyVersion =
        if builtins.length cmakeProjectVersionMatches == 1 then
          builtins.head (builtins.head cmakeProjectVersionMatches)
        else
          throw "Cannot parse exactly one project VERSION major.minor.patch declaration from CMakeLists.txt";

      pkgsFor = system: import nixpkgs { inherit system; };

      opencv5For = pkgs: pkgs.callPackage ./nix/opencv5.nix { };


      howdyNextFor = system:
        let
          pkgs = pkgsFor system;
          # Use the downloader's pins. Adjacent C++ string literals form one URL.
          manifest = builtins.readFile ./src/model_assets/include/model_assets/opencv_model_manifest.hpp;
          modelFields = builtins.filter builtins.isList (builtins.split
            ''[.]url[[:space:]]*=[[:space:]]*([^,]+),[[:space:]]*[.]sha256[[:space:]]*=[[:space:]]*"([0-9a-f]+)"''
            manifest);
          modelFiles = assert builtins.length modelFields == 2; map (fields:
            pkgs.fetchurl {
              url = builtins.replaceStrings [ "\"" " " "\n" "\t" ] [ "" "" "" "" ] (builtins.head fields);
              sha256 = builtins.elemAt fields 1;
            }) modelFields;
        in
        pkgs.stdenv.mkDerivation {
          pname = "howdy-next";
          version = howdyVersion;
          src = ./.;

          strictDeps = true;

          nativeBuildInputs = [
            pkgs.cmake
            pkgs.ninja
            pkgs.pkg-config
            pkgs.gettext
          ];

          buildInputs = [
            pkgs.curl
            pkgs.inih
            pkgs.libevdev
            pkgs.openssl
            (opencv5For pkgs)
            pkgs.pam
            pkgs.yyjson
          ];

          cmakeFlags = [
            "-DCMAKE_INSTALL_SYSCONFDIR=/etc"
            "-DHOWDY_MODELS_DIR=/var/lib/howdy/models"
            "-DHOWDY_USER_MODELS_DIR=/var/lib/howdy/user-models"
            "-DHOWDY_AUTH_HELPER_PATH=/run/wrappers/bin/howdy-auth-helper"
            "-DHOWDY_INSTALL_AUTH_HELPER_SETUID=OFF"
            "-DHOWDY_LICENSES_INSTALL_DIR=share/licenses/howdy-next"
          ];

          # CMake's install scripts must be staged: /etc and /var are host
          # paths at runtime, never paths the derivation may write directly.
          installPhase = ''
            runHook preInstall
            howdyInstallRoot=$(mktemp -d)
            DESTDIR="$howdyInstallRoot" cmake --install .
            mkdir -p "$out"
            cp -a "$howdyInstallRoot/$out/." "$out/"
            install -Dm0640 "$howdyInstallRoot/etc/howdy/config.ini" \
              "$out/share/howdy/config.ini"
            runHook postInstall
          '';

          doCheck = true;
          nativeCheckInputs = [ pkgs.gitMinimal pkgs.glibcLocales pkgs.mandoc pkgs.python3 ];
          # Raw ONNX files are data, not stdenv setup hooks.
          passthru.modelFiles = modelFiles;
          checkPhase = ''
            runHook preCheck
            export LOCALE_ARCHIVE=${pkgs.glibcLocales}/lib/locale/locale-archive
            export HOWDY_FACE_MODEL_FIXTURE_DIR="$TMPDIR/howdy-models"
            mkdir -m 0755 "$HOWDY_FACE_MODEL_FIXTURE_DIR"
            ${pkgs.lib.concatMapStringsSep "\n" (model: ''
              install -m 0644 ${model} "$HOWDY_FACE_MODEL_FIXTURE_DIR/${model.name}"
            '') modelFiles}
            src/cli/tests/howdy_download_models_test --verify-fixtures "$HOWDY_FACE_MODEL_FIXTURE_DIR"
            testDir="$PWD"
            (
              cd ..
              ctest --preset release --test-dir "$testDir" --no-tests=error --output-junit "$testDir/ctest.xml"
              python3 ci/check_ctest.py --pinned "$testDir/ctest.xml"
            )
            runHook postCheck
          '';

          doInstallCheck = true;
          installCheckPhase = ''
            runHook preInstallCheck
            test -x "$out/bin/howdy"
            test -x "$out/libexec/howdy/howdy-compare"
            test -x "$out/libexec/howdy/howdy-auth-helper"
            test ! -u "$out/libexec/howdy/howdy-auth-helper"
            test -s "$out/lib/security/pam_howdy.so"
            test -s "$out/share/howdy/config.ini"
            test ! -e "$out/etc"
            test ! -e "$out/var"
            runHook postInstallCheck
          '';

          meta = {
            description = "C++ facial-recognition authentication for Linux";
            homepage = "https://github.com/nathawatc/howdy-next";
            license = pkgs.lib.licenses.gpl3Plus;
            mainProgram = "howdy";
            platforms = systems;
          };
        };
    in
    {
      packages = forAllSystems (system:
        let
          pkgs = pkgsFor system;
          package = howdyNextFor system;
          ciRuntime = pkgs.buildEnv {
            name = "howdy-ci-runtime";
            # Actions need Node, not npm or Corepack.
            paths = [ pkgs.nodejs-slim pkgs.jq ];
          };
          inputs = package.nativeBuildInputs ++ package.buildInputs
            ++ package.nativeCheckInputs;
        in
        {
          default = package;
          howdy-next = package;
          ci-runtime = ciRuntime;
          # Keep package build inputs, CI runtime tools, and nixpkgs available
          # after image garbage collection without prebuilding Howdy itself.
          ci-dependencies =
            pkgs.writeText "howdy-ci-dependencies" (pkgs.lib.concatMapStringsSep "\n" toString (
              [ nixpkgs.outPath ciRuntime package.stdenv ] ++ package.modelFiles
              ++ pkgs.lib.concatMap (input: [ input (pkgs.lib.getDev input) ]) inputs
            ));
        });

      devShells = forAllSystems (system:
        let
          pkgs = pkgsFor system;
          package = howdyNextFor system;
        in
        {
          default = pkgs.mkShell {
            strictDeps = true;

            inputsFrom = [ package ];

            packages = [
              pkgs.ccache
              pkgs.git
            ];
          };
        });

      nixosModules.default = { config, lib, pkgs, ... }:
        let
          cfg = config.services.howdy-next;
        in
        {
          options.services.howdy-next = {
            enable = lib.mkEnableOption "Howdy Next facial authentication";

            package = lib.mkOption {
              type = lib.types.package;
              default = self.packages.${pkgs.stdenv.hostPlatform.system}.howdy-next;
              defaultText = lib.literalExpression
                "inputs.howdy-next.packages.\${pkgs.stdenv.hostPlatform.system}.howdy-next";
              description = "Howdy Next package to install.";
            };
          };

          config = lib.mkIf cfg.enable {
            environment.systemPackages = [ cfg.package ];

            # Extend the packaged Polkit helper unit without changing PAM policy.
            # PrivateDevices=yes upstream hides cameras and the prompt input device.
            systemd.services."polkit-agent-helper@" = lib.mkIf config.security.polkit.enable {
              serviceConfig = {
                PrivateDevices = false;
                DeviceAllow = [
                  "char-video4linux rw"
                  "/dev/uinput rw"
                ];
              };
            };

            # NixOS supplies setuid through /run/wrappers/bin. The helper in
            # /nix/store remains an ordinary executable.
            security.wrappers.howdy-auth-helper = {
              source = "${cfg.package}/libexec/howdy/howdy-auth-helper";
              owner = "root";
              group = "root";
              setuid = true;
            };

            # Runtime config and model/log state must stay mutable and outside
            # the immutable package output. C copies template only when absent.
            systemd.tmpfiles.rules = [
              "d /etc/howdy 0750 root root -"
              "C /etc/howdy/config.ini 0640 root root - ${cfg.package}/share/howdy/config.ini"
              # Non-root howdy-compare opens the shared ONNX files itself, not via the helper.
              "d /var/lib/howdy 0755 root root -"
              "d /var/lib/howdy/models 0755 root root -"
              "d /var/lib/howdy/user-models 0750 root root -"
              "d /var/log/howdy 0750 root root -"
            ];
          };
        };

      checks = forAllSystems (system:
        let
          pkgs = pkgsFor system;
          package = howdyNextFor system;
          moduleConfig = nixpkgs.lib.nixosSystem {
            inherit system;
            modules = [
              self.nixosModules.default
              ({ ... }: {
                services.howdy-next.enable = true;
                security.polkit.enable = true;
              })
            ];
          };
          moduleConfigWithoutPolkit = nixpkgs.lib.nixosSystem {
            inherit system;
            modules = [
              self.nixosModules.default
              ({ ... }: {
                services.howdy-next.enable = true;
                security.polkit.enable = false;
              })
            ];
          };
          howdyModule = moduleConfig.config.services.howdy-next;
          tmpfiles = moduleConfig.config.systemd.tmpfiles.rules;
          wrapper = moduleConfig.config.security.wrappers.howdy-auth-helper;
          polkitHelper = moduleConfig.config.systemd.services."polkit-agent-helper@";
        in
        {
          package = package;
          module =
            assert howdyModule.enable;
            assert howdyModule.package == package;
            assert polkitHelper.name == "polkit-agent-helper@.service";
            assert polkitHelper.overrideStrategy == "asDropinIfExists";
            assert polkitHelper.serviceConfig.PrivateDevices == false;
            assert polkitHelper.serviceConfig.DeviceAllow == [
              "char-video4linux rw"
              "/dev/uinput rw"
            ];
            assert polkitHelper.serviceConfig.StandardError == "journal";
            assert moduleConfigWithoutPolkit.config.services.howdy-next.enable;
            assert !(moduleConfigWithoutPolkit.config.systemd.services ? "polkit-agent-helper@");
            assert !(moduleConfigWithoutPolkit.config.systemd.units ? "polkit-agent-helper@.service");
            assert moduleConfig.config.security.wrapperDir == "/run/wrappers/bin";
            assert wrapper.setuid;
            assert wrapper.owner == "root";
            assert wrapper.group == "root";
            assert wrapper.source == "${package}/libexec/howdy/howdy-auth-helper";
            assert nixpkgs.lib.all (rule: nixpkgs.lib.elem rule tmpfiles) [
              "d /etc/howdy 0750 root root -"
              "C /etc/howdy/config.ini 0640 root root - ${package}/share/howdy/config.ini"
              "d /var/lib/howdy 0755 root root -"
              "d /var/lib/howdy/models 0755 root root -"
              "d /var/lib/howdy/user-models 0750 root root -"
            ];
            pkgs.runCommand "howdy-next-module-evaluation" { } "touch $out";
        });
    };
}

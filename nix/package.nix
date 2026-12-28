{ pkgs, systems, nixpkgs }:
let
  cmakeProjectVersionMatches = builtins.filter (match: match != null) (
    map
      (line: builtins.match
        "[[:space:]]*VERSION[[:space:]]+([0-9]+[.][0-9]+[.][0-9]+)[[:space:]]*"
        line)
      (builtins.filter builtins.isString (builtins.split "\n" (builtins.readFile ../CMakeLists.txt)))
  );
  howdyVersion =
    if builtins.length cmakeProjectVersionMatches == 1 then
      builtins.head (builtins.head cmakeProjectVersionMatches)
    else
      throw "Cannot parse exactly one project VERSION major.minor.patch declaration from CMakeLists.txt";

  # Use the downloader's pins. Adjacent C++ string literals form one URL.
  manifest = builtins.readFile ../src/model_assets/include/model_assets/opencv_model_manifest.hpp;
  modelFields = builtins.filter builtins.isList (builtins.split
    ''[.]url[[:space:]]*=[[:space:]]*([^,]+),[[:space:]]*[.]sha256[[:space:]]*=[[:space:]]*"([0-9a-f]+)"''
    manifest);
  modelFiles = assert builtins.length modelFields == 2; map (fields:
    pkgs.fetchurl {
      url = builtins.replaceStrings [ "\"" " " "\n" "\t" ] [ "" "" "" "" ] (builtins.head fields);
      sha256 = builtins.elemAt fields 1;
    }) modelFields;

  package = pkgs.stdenv.mkDerivation {
    pname = "howdy-next";
    version = howdyVersion;
    src = ../.;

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
      (pkgs.callPackage ./opencv5.nix { })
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
        ctest --preset release --test-dir "$testDir" --output-junit "$testDir/ctest.xml"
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

  ciRuntime = pkgs.buildEnv {
    name = "howdy-ci-runtime";
    # Actions need Node, not npm or Corepack.
    paths = [ pkgs.nodejs-slim pkgs.jq ];
  };
  # With doCheck, mkDerivation folds nativeCheckInputs into nativeBuildInputs.
  inputs = package.nativeBuildInputs ++ package.buildInputs;
in
{
  packages = {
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
  };

  devShell = pkgs.mkShell {
    strictDeps = true;

    inputsFrom = [ package ];

    packages = [
      pkgs.ccache
      pkgs.git
    ];
  };
}

{
  lib,
  rustPlatform,
  fetchurl,
  linkFarm,
  gettext,
  pkg-config,
  libseccomp,
  pam,
  wayland,
  libxkbcommon,
  libx11,
  libxcursor,
  libxi,
}:
let
  # xtask checks the models against THIRD_PARTY_NOTICES.md too.
  models = lib.mapAttrs (_: fetchurl) {
    "face_detection_yunet_2026may.onnx" = {
      url = "https://github.com/opencv/opencv_zoo/raw/26cc381e4d2594bb9f47a26eb8fd96c94a13660d/models/face_detection_yunet/face_detection_yunet_2026may.onnx";
      sha256 = "ebafce4e3c118d6554634be5c27ab333b4c047a9a8c3faf1d7cf93101c22f0f0";
    };
    "MobileFaceNet.onnx" = {
      url = "https://github.com/foamliu/MobileFaceNet/raw/a6cc9032a659b615f477833e1a70b5e7931bcccc/weights/MobileFaceNet.onnx";
      sha256 = "b7120c095d60094f28a4a54ba6a8bf51b297a6273fb40ef6350dfec1f63d9507";
    };
  };
in
rustPlatform.buildRustPackage {
  pname = "howdy-next";
  version = (lib.importTOML ../../Cargo.toml).workspace.package.version;
  src = ../..;
  cargoLock.lockFile = ../../Cargo.lock;

  strictDeps = true;
  nativeBuildInputs = [
    gettext
    pkg-config
  ];
  buildInputs = [
    libseccomp
    pam
    wayland
  ];

  # The programs refuse models below /nix/store, because its group can write there. The module
  # copies them to modelsdir.
  buildPhase = ''
    runHook preBuild
    cargo xtask dist --models ${linkFarm "howdy-next-models" models} prefix=$out \
      modelsdir=/etc/howdy-next/models \
      authhelper=/run/wrappers/bin/howdy-next-auth-helper
    runHook postBuild
  '';

  # Many tests need /usr/bin, setuid files or a process without no_new_privs, which the build sandbox
  # does not offer. test.nix covers the installed programs.
  doCheck = false;

  installPhase = ''
    runHook preInstall
    DESTDIR=$PWD/root target/dist/xtask install --no-setuid
    mv root$out $out
    install -Dm644 root/etc/howdy-next/config.toml -t $out/share/howdy-next
    runHook postInstall
  '';

  # The preview window loads these when it opens.
  postFixup = ''
    patchelf --add-rpath ${
      lib.makeLibraryPath [
        libxkbcommon
        libx11
        libxcursor
        libxi
      ]
    } $out/bin/howdy-next
  '';

  passthru = { inherit models; };

  meta = {
    description = "Small and simple face authentication for Linux";
    homepage = "https://github.com/nathawatc/howdy-next";
    license = lib.licenses.gpl3Plus;
    mainProgram = "howdy-next";
    platforms = [
      "x86_64-linux"
      "aarch64-linux"
    ];
  };
}

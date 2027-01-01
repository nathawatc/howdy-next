# Like the other packages, this never enables a PAM service.
self:
{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.services.howdy-next;
in
{
  options.services.howdy-next = {
    enable = lib.mkEnableOption "Howdy Next face authentication";
    package = lib.mkOption {
      type = lib.types.package;
      default = self.packages.${pkgs.stdenv.hostPlatform.system}.howdy-next;
      defaultText = lib.literalExpression "howdy-next.packages.\${system}.howdy-next";
      description = "The Howdy Next package to use.";
    };
  };

  config = lib.mkIf cfg.enable {
    environment.systemPackages = [ cfg.package ];

    security.wrappers.howdy-next-auth-helper = {
      source = "${cfg.package}/libexec/howdy-next/howdy-next-auth-helper";
      owner = "root";
      group = "root";
      setuid = true;
    };

    # An explicit mode makes NixOS copy the file instead of linking to the store.
    environment.etc = lib.mapAttrs' (
      name: source:
      lib.nameValuePair "howdy-next/models/${name}" {
        inherit source;
        mode = "0644";
      }
    ) cfg.package.models;

    # C and f keep an existing file. The comparison worker runs as the user and reads the models,
    # so only config.toml is private.
    systemd.tmpfiles.rules = [
      "d /etc/howdy-next 0755 root root -"
      "C /etc/howdy-next/config.toml 0640 root root - ${cfg.package}/share/howdy-next/config.toml"
      "d /var/lib/howdy-next 0755 root root -"
      "d /var/lib/howdy-next/user-models 0700 root root -"
      "f /var/lib/howdy-next/user-models/.writers.lock 0600 root root -"
    ];

    # The same settings as crates/xtask/10-howdy-next.conf.
    systemd.services."polkit-agent-helper@" = lib.mkIf config.security.polkit.enable {
      serviceConfig = {
        PrivateDevices = false;
        DeviceAllow = [
          "char-video4linux rw"
          "/dev/uinput rw"
        ];
      };
    };
  };
}

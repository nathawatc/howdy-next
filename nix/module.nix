{ self, nixpkgs }:
{
  module = { config, lib, pkgs, ... }:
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

  check = { pkgs, system, package }:
    let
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
}

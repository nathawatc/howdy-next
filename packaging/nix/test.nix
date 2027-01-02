# Check in a virtual machine what only NixOS does: run Howdy Next from the store, with the setuid
# wrapper, the model copies and the files of module.nix. It needs no camera and no face.
self:
{ pkgs, ... }:
{
  name = "howdy-next";

  nodes.machine =
    { config, ... }:
    {
      imports = [ self.nixosModules.default ];
      services.howdy-next.enable = true;
      security.polkit.enable = true;

      users.users.alice.isNormalUser = true;
      environment.systemPackages = [ pkgs.pamtester ];
      security.pam.services.locker.text = ''
        auth required ${config.services.howdy-next.package}/lib/security/pam_howdy_next.so
      '';
    };

  testScript = ''
    machine.wait_for_unit("multi-user.target")

    with subtest("The programs accept the models"):
        # The models load before the camera opens. The comparison reads them as the user.
        error = machine.fail("howdy-next test --headless --device /dev/video9 2>&1")
        assert "cannot open camera" in error, error
        machine.succeed("su - alice -c 'cat /etc/howdy-next/models/*.onnx > /dev/null'")

    with subtest("PAM without privileges reaches the comparison through the wrapper"):
        users = "/var/lib/howdy-next/user-models"
        machine.succeed(f"echo damaged | install -m 600 /dev/stdin {users}/$(printf alice | b2sum | cut -d' ' -f1).bin")
        machine.fail("su - alice -c 'pamtester locker alice authenticate'")
        # The journal may store the message only after pamtester exits.
        machine.wait_until_succeeds("journalctl -b -t pamtester -g 'Face verification failed: invalid enrollment storage'", timeout=30)

    with subtest("The polkit helper can use cameras"):
        machine.succeed("systemctl show -P PrivateDevices polkit-agent-helper@test.service | grep -x no")
        machine.succeed("systemctl show -P DeviceAllow polkit-agent-helper@test.service | grep char-video4linux")
  '';
}

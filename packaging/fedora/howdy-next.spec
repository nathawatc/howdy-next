# For Fedora and openSUSE Tumbleweed. The rpm job in .github/workflows/ci.yml has the build commands.
# rpmbuild downloads the models, and xtask checks them against THIRD_PARTY_NOTICES.md. Cargo
# downloads the crates that Cargo.lock pins, so the build needs network access.

Name:           howdy-next
Version:        4.0.0~dev%{?snapshot:^%{snapshot}}
Release:        1%{?dist}
Summary:        Small and simple face authentication for Linux
# The program, then the models and the statically linked crates.
License:        GPL-3.0-or-later AND Apache-2.0 AND BSD-3-Clause AND ISC AND MIT AND Unicode-3.0
URL:            https://github.com/nathawatc/howdy-next
Source0:        howdy-next.tar.gz
Source1:        https://github.com/opencv/opencv_zoo/raw/26cc381e4d2594bb9f47a26eb8fd96c94a13660d/models/face_detection_yunet/face_detection_yunet_2026may.onnx
Source2:        https://github.com/foamliu/MobileFaceNet/raw/a6cc9032a659b615f477833e1a70b5e7931bcccc/weights/MobileFaceNet.onnx
ExclusiveArch:  x86_64 aarch64

BuildRequires:  cargo >= 1.95
BuildRequires:  rust >= 1.95
BuildRequires:  gcc
BuildRequires:  gettext
BuildRequires:  pkgconf
BuildRequires:  libseccomp-devel
BuildRequires:  pam-devel
BuildRequires:  wayland-devel
BuildRequires:  selinux-policy-devel
BuildRequires:  systemd-rpm-macros

Requires:       (%{name}-selinux = %{version}-%{release} if selinux-policy-targeted)
# The preview window loads these when it opens. Fedora and openSUSE name the packages differently.
Recommends:     libxkbcommon.so.0()(64bit)
Recommends:     (libX11.so.6()(64bit) if /usr/bin/Xorg)
Recommends:     (libXcursor.so.1()(64bit) if /usr/bin/Xorg)
Recommends:     (libXi.so.6()(64bit) if /usr/bin/Xorg)

%description
Howdy Next recognizes your face with a webcam or an infrared camera and lets
you log in without typing your password. It is designed to be small, does one
job, and keeps your face data on your computer.

A photo or a screen can fool an RGB webcam. Use an infrared camera when
possible. It is harder to fool, but not impossible. Keep password
authentication available.

The package does not change any PAM service. See pam_howdy_next(8) for examples.

%package selinux
Summary:        SELinux policy for Howdy Next
License:        GPL-3.0-or-later
BuildArch:      noarch
Requires:       selinux-policy-targeted
Requires(post): policycoreutils
Requires(postun): policycoreutils

%description selinux
Lets the login screen and text console logins use Howdy Next.

%prep
%autosetup -n howdy-next

%build
cargo xtask dist --models %{_sourcedir} prefix=%{_prefix} libdir=%{_libdir} libexecdir=%{_libexecdir}

%install
DESTDIR=%{buildroot} target/dist/xtask install
install -Dpm644 packaging/fedora/howdy-next.cil \
  %{buildroot}%{_datadir}/selinux/packages/targeted/howdy-next.cil
%find_lang howdy-next

%post selinux
%selinux_modules_install -s targeted %{_datadir}/selinux/packages/targeted/howdy-next.cil

%postun selinux
%selinux_modules_uninstall -s targeted howdy-next

%files -f howdy-next.lang
%license %{_licensedir}/howdy-next/
%{_bindir}/howdy-next
%dir %{_libexecdir}/howdy-next
%{_libexecdir}/howdy-next/howdy-next-compare
# A screen locker runs as the user and needs that user's enrollment.
%attr(4755,root,root) %{_libexecdir}/howdy-next/howdy-next-auth-helper
%{_libdir}/security/pam_howdy_next.so
%{_datadir}/howdy-next/
%{_datadir}/bash-completion/completions/howdy-next
%{_datadir}/zsh/site-functions/_howdy-next
%{_datadir}/fish/vendor_completions.d/howdy-next.fish
%{_mandir}/man1/howdy-next.1*
%{_mandir}/man5/howdy-next.toml.5*
%{_mandir}/man8/pam_howdy_next.8*
%dir %{_unitdir}/polkit-agent-helper@.service.d
%{_unitdir}/polkit-agent-helper@.service.d/10-howdy-next.conf
%dir %attr(0750,root,root) %{_sysconfdir}/howdy-next
%config(noreplace) %attr(0640,root,root) %{_sysconfdir}/howdy-next/config.toml
%dir %{_sharedstatedir}/howdy-next
%dir %attr(0700,root,root) %{_sharedstatedir}/howdy-next/user-models
%attr(0600,root,root) %{_sharedstatedir}/howdy-next/user-models/.writers.lock

%files selinux
%{_datadir}/selinux/packages/targeted/howdy-next.cil

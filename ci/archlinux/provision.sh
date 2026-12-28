#!/usr/bin/env bash
set -euo pipefail

check_signatures() {
	local scope=$1 policy=$2 flag
	# Arch databases may be unsigned, but any signatures must be trusted.
	for flag in PackageRequired PackageTrustedOnly DatabaseTrustedOnly; do
		if ! grep -Fxq "$flag" <<< "$policy"; then
			echo "Unsafe pacman SigLevel for $scope: missing $flag" >&2
			exit 1
		fi
	done
}

if [[ $(uname -m) == aarch64 ]]; then
	# Check the official build key in the pinned base's trust chain, not an exclusive signer list.
	key=68B3537F39A313B3E574D06777193F152BDBE6A6
	keyring=$(pacman-conf GPGDir)
	gpg --batch --no-autostart --homedir "${keyring:?Missing pacman keyring directory}" --with-colons --fingerprint "$key" \
		| awk -F: -v key="$key" '
			$1 == "pub" { trusted = ($2 == "f" || $2 == "u") }
			$1 == "fpr" { if (trusted && $10 == key) found = 1; trusted = 0 }
			END { exit !found }'
	grep -Fx "$key:4:" /usr/share/pacman/keyrings/archlinuxarm-trusted > /dev/null
fi

policy=$(pacman-conf SigLevel)
check_signatures global "$policy"
repos=$(pacman-conf --repo-list)
while IFS= read -r repo; do
	# pacman-conf prints nothing for repositories inheriting the global policy.
	policy=$(pacman-conf --repo "$repo" SigLevel)
	if [[ -n $policy ]]; then
		check_signatures "$repo" "$policy"
	fi
done <<< "${repos:?No pacman repositories configured}"

# Arch's OpenCV HighGUI needs qt6-base for the `howdy test` preview.
pacman -Syu --needed --noconfirm \
	'cmake>=3.31' \
	ccache \
	'clang>=23' \
	'curl>=7.85.0' \
	gcc \
	gettext \
	git \
	libevdev \
	libxml2 \
	'libinih>=59' \
	make \
	mandoc \
	nodejs \
	util-linux \
	openssl \
	'opencv>=5.0.0' \
	pam \
	pkgconf \
	qt6-base \
	'yyjson>=0.12.0'

# Both bases skip locale sources. Reinstall only glibc after allowing these two.
sed -i 's|usr/share/i18n/\*|& !usr/share/i18n/locales/nl_NL !usr/share/i18n/locales/th_TH|' /etc/pacman.conf
pacman -S --noconfirm 'glibc>=2.36'
sed -Ei '/^#(nl_NL|th_TH)\.UTF-8 UTF-8/s/^#//' /etc/locale.gen
locale-gen
LC_ALL=nl_NL.UTF-8 locale decimal_point | grep -Fx ',' > /dev/null
locale -a | grep -Fx th_TH.utf8 > /dev/null
rm -rf /var/cache/pacman/pkg/*

# Refuse to commit local signing material; the bases supply public trust.
keyring=$(pacman-conf GPGDir)
cd -- "${keyring:?Missing pacman keyring directory}"
secret=$(find . -maxdepth 1 \
	\( -name private-keys-v1.d -o -name openpgp-revocs.d \) \
	! \( -type d -empty \) -print -quit)
if [[ -s secring.gpg || -n $secret ]]; then
	echo 'Unexpected pacman signing material or invalid keyring layout' >&2
	exit 1
fi

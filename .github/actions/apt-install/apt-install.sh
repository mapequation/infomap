#!/usr/bin/env bash
# Install $PACKAGES with apt, each call bounded by a timeout, up to three
# attempts that alternate between the Azure and the Ubuntu archive mirrors.
# See action.yml for why.
set -uo pipefail

# Split on spaces and newlines alike.
read -r -d '' -a pkgs <<<"$PACKAGES" || true
missing=()
for pkg in "${pkgs[@]}"; do
  if ! dpkg-query -W -f='${Status}' "$pkg" 2>/dev/null | grep -q 'ok installed'; then
    missing+=("$pkg")
  fi
done
if [ "${#missing[@]}" -eq 0 ]; then
  echo "Already installed: ${pkgs[*]}"
  exit 0
fi

install_opts=(-y)
if [ "$INSTALL_RECOMMENDS" = "false" ]; then
  install_opts+=(--no-install-recommends)
fi

# Give up on a silent connection after 30 s instead of apt's default 120 s.
printf '%s\n' \
  'Acquire::Retries "3";' \
  'Acquire::http::Timeout "30";' \
  'Acquire::https::Timeout "30";' \
  'DPkg::Lock::Timeout "120";' |
  sudo tee /etc/apt/apt.conf.d/80-ci-timeouts >/dev/null

azure='http://azure.archive.ubuntu.com/ubuntu/'
ubuntu='http://archive.ubuntu.com/ubuntu/'

use_mirrors() {
  # The image reads its archive from mirror+file:/etc/apt/apt-mirrors.txt and
  # falls back to the next line only when a mirror fails, not when it is slow.
  printf '%s\tpriority:1\n%s\tpriority:2\n' "$1" "$2" | sudo tee /etc/apt/apt-mirrors.txt >/dev/null
  # An image that lists the archive directly would bypass the file above.
  sudo sed -i -E "s#https?://(azure\.archive\.ubuntu\.com|archive\.ubuntu\.com|mirrors\.edge\.kernel\.org)/ubuntu#${1%/}#g" \
    /etc/apt/sources.list.d/*.sources /etc/apt/sources.list 2>/dev/null || true
}

clear_stalled_apt() {
  # timeout stops apt-get, not always the download methods or dpkg it started,
  # and those keep holding the locks the next attempt needs.
  sudo pkill -9 -x apt-get || true
  sudo pkill -9 -x dpkg || true
  sudo pkill -9 -f '/usr/lib/apt/methods/' || true
  sudo rm -f /var/lib/dpkg/lock /var/lib/dpkg/lock-frontend /var/lib/apt/lists/lock /var/cache/apt/archives/lock
  sudo dpkg --configure -a || true
}

for attempt in 1 2 3; do
  if [ $((attempt % 2)) -eq 1 ]; then
    use_mirrors "$azure" "$ubuntu"
  else
    use_mirrors "$ubuntu" "$azure"
  fi
  echo "::group::apt attempt $attempt: ${missing[*]} (first mirror $(head -n 1 /etc/apt/apt-mirrors.txt | cut -f 1))"

  sudo timeout -k 10 180 apt-get update
  rc=$?
  if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
    echo "::endgroup::"
    echo "::warning::apt-get update stalled for 3 minutes (attempt $attempt); retrying on the other mirror"
    clear_stalled_apt
    continue
  elif [ "$rc" -ne 0 ]; then
    # A third-party repo in the runner image (azure-cli, chrome, ...) can 403,
    # which fails `apt-get update` even when the Ubuntu archive we install from
    # downloaded fine. The install is the real gate.
    echo "::warning::apt-get update reported errors; continuing to the install"
  fi

  if sudo timeout -k 10 300 apt-get install "${install_opts[@]}" "${missing[@]}"; then
    echo "::endgroup::"
    exit 0
  fi
  echo "::endgroup::"
  echo "::warning::apt-get install failed or stalled (attempt $attempt); retrying on the other mirror"
  clear_stalled_apt
done

echo "::error::Could not install ${missing[*]} after 3 attempts"
exit 1

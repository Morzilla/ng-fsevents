#!/bin/bash
# packaging/ppa.sh SERIES [binary|source] [PPA_REVISION]: a Debian package of ng-fsevents for an Ubuntu release (resolute,
# stonking...), from the last pushed commit of this checkout (the same snapshot as the Fedora spec). Run inside an
# Ubuntu container or machine with the build tools (devscripts, debhelper, equivs).
#   binary  builds the .deb here, after installing the build dependencies (to test the packaging)
#   source  builds the source package for Launchpad, unsigned: then debsign -k KEY *_source.changes and
#           dput ppa:mori-daniele/desktop-ng *_source.changes. DEBEMAIL: the address of the signing key (the changelog's)
set -euo pipefail
SERIES=${1:?series}; MODE=${2:-binary}; REV=${3:-1}
HERE="$(cd "$(dirname "$0")/.." && pwd)"
COMMIT=$(git -C "$HERE" rev-parse HEAD); SHORT=${COMMIT:0:7}
DATE=$(git -C "$HERE" log -1 --format=%cd --date=format:%Y%m%d%H%M)
UPSTREAM="0.3+${DATE}git${SHORT}"
VERSION="${UPSTREAM}-0ppa${REV}~${SERIES}1"
WORK=${WORK:-$(mktemp -d)}
cd "$WORK"
git -C "$HERE" archive --format=tar.gz --prefix="ng-fsevents-${UPSTREAM}/" "$COMMIT" > "ng-fsevents_${UPSTREAM}.orig.tar.gz"
tar xzf "ng-fsevents_${UPSTREAM}.orig.tar.gz"
cd "ng-fsevents-${UPSTREAM}"
cp -r "$HERE/packaging/debian" debian # (the packaging of the checkout, committed or not)
cat > debian/changelog <<EOT
ng-fsevents (${VERSION}) ${SERIES}; urgency=medium

  * Snapshot ${SHORT} of the main branch (https://github.com/Morzilla/ng-fsevents/commit/${COMMIT}).

 -- ${DEBFULLNAME:-Morzilla} <${DEBEMAIL:-3956663+Morzilla@users.noreply.github.com}>  $(LC_ALL=C date -R)
EOT
if [ "$MODE" = source ]; then
    dpkg-buildpackage -S -sa -d -us -uc # (signed afterwards, where the key is)
else
    mk-build-deps -i -r $([ "$(id -u)" = 0 ] || echo "-s sudo") -t "apt-get -y --no-install-recommends" debian/control >/dev/null
    dpkg-buildpackage -b -us -uc -j"$(nproc)"
fi
echo "built in $WORK"

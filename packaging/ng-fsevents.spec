# SPDX-License-Identifier: CC0-1.0
%global commit      643112f4b92216b7da80d9f521fec1053c47b5da
%global shortcommit %(c=%{commit}; echo ${c:0:7})
%global snapdate    202612041211
# snapdate: date and time of the commit (YYYYMMDDHHMM), so that two snapshots of one day sort in order

Name:           ng-fsevents
Version:        0.3^%{snapdate}git%{shortcommit}
Release:        1%{?dist}
Summary:        Journal of what changes in the users' home folders
License:        LGPL-2.1-or-later AND CC0-1.0
URL:            https://github.com/Morzilla/ng-fsevents
Source0:        %{url}/archive/%{commit}/ng-fsevents-%{shortcommit}.tar.gz

BuildRequires:  cmake >= 3.20
BuildRequires:  gcc-c++
BuildRequires:  qt6-qtbase-devel >= 6.4
BuildRequires:  systemd-rpm-macros
%{?systemd_requires}
Requires:       dbus-common
Enhances:       ng-recent

%description
A small system service that asks the kernel (fanotify) what changes in the
home folders and keeps a short journal of it: which files were made, changed
or moved, when, and by which program. It records names and times, never the
contents of a file, and each user can read only their own entries, over D-Bus
(org.ng.FsEvents1). With it, the "Recent Files" of ng-recent, shown by Dolphin
NG and Dialog NG, also tells what happened while no file manager was open and
names the application that did it.

The service runs as root with only the two capabilities fanotify needs. It
cannot watch a home folder on overlayfs, a network filesystem or FUSE.

%prep
%autosetup -n ng-fsevents-%{commit}

%build
%cmake -DSYSTEMD_SYSTEM_UNIT_DIR=%{_unitdir} -DDBUS_SYSTEM_POLICY_DIR=%{_datadir}/dbus-1/system.d
%cmake_build

%install
%cmake_install
# installing the package is asking for the service: enabled by a preset, as Fedora wants it
install -Dm644 /dev/stdin %{buildroot}%{_presetdir}/90-ng-fsevents.preset <<PRESET
enable ng-fsevents.service
PRESET

%post
%systemd_post ng-fsevents.service
# (the first time, started as well: what it is for begins with it running)
if [ $1 -eq 1 ] && [ -d /run/systemd/system ]; then
    systemctl start ng-fsevents.service >/dev/null 2>&1 \
        || echo "ng-fsevents: the service did not start, so nothing is recorded yet. See: systemctl status ng-fsevents" >&2
fi

%preun
%systemd_preun ng-fsevents.service

%postun
%systemd_postun_with_restart ng-fsevents.service

%files
%license LICENSES/LGPL-2.1-or-later.txt LICENSES/CC0-1.0.txt
%doc README.md
%{_libexecdir}/ng-fseventsd
%{_unitdir}/ng-fsevents.service
%{_presetdir}/90-ng-fsevents.preset
%{_datadir}/dbus-1/system.d/org.ng.FsEvents1.conf
%dir %{_sysconfdir}/ng-fsevents
%config(noreplace) %{_sysconfdir}/ng-fsevents/exclude
%config(noreplace) %{_sysconfdir}/ng-fsevents/always

%changelog
* Fri Dec 04 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.3^202612041211git643112f-1
- Folders recorded all the same, hidden or left out: /etc/ng-fsevents/always (Telegram's downloads, Flatpak applications' Downloads) and ~/.config/ng-fsevents/always

* Mon Nov 30 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.3^202611292334gite6893a7-1
- DayCounts and Returns: how many files each day holds and how often each was worked on
- Review fixes: lists that reload reach the mounts, folder names and links in the include list, bounds

* Sun Nov 29 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.3^202611292235gitce8231b-1
- Nothing is left out by the program itself: hidden folders and files and the disks of virtual machines are listed in /etc/ng-fsevents/exclude, a configuration file
- A list of the only things to record: /etc/ng-fsevents/include and ~/.config/ng-fsevents/include
- A folder's name with * or ? in the lists is every folder of that name

* Sun Nov 29 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.3^202611292229git0d6235a-1
- Nothing is left out by the program itself: the disks of virtual machines are listed in /etc/ng-fsevents/exclude, a configuration file
- A list of the only things to record: /etc/ng-fsevents/include and ~/.config/ng-fsevents/include

* Sun Nov 29 2026 Morzilla <3956663+Morzilla@users.noreply.github.com> - 0.3^202611292157gitc185b3d-1
- First package

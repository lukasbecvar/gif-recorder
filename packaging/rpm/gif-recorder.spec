# RPM package for Fedora (and other rpm distributions with the same library
# names). Built by packaging/rpm/Dockerfile from the checked-out sources:
#
#   rpmbuild -bb gif-recorder.spec --define "_sourcedir /src" \
#            --define "app_version 1.2.0"
#
# app_version is the upstream version as given to build.sh; RPM does not allow
# '-' in Version, so it is turned into '~' (1.2.0-rc1 -> 1.2.0~rc1, which also
# sorts before 1.2.0).

%{!?app_version: %global app_version 1.1.0}
%global debug_package %{nil}
# shared build machine: at most two compile jobs
%global _smp_ncpus_max 2

Name:           gif-recorder
Version:        %{lua: print((rpm.expand("%{app_version}"):gsub("-", "~")))}
Release:        1%{?dist}
Summary:        Animated GIF screen recorder for Wayland and X11
License:        MIT
URL:            https://github.com/lukasbecvar/gif-recorder

BuildRequires:  gcc-c++
BuildRequires:  cmake
BuildRequires:  ninja-build
BuildRequires:  pkgconfig(wayland-client)
BuildRequires:  pkgconfig(wayland-cursor)
BuildRequires:  pkgconfig(wayland-protocols)
BuildRequires:  wayland-devel
BuildRequires:  pkgconfig(libpipewire-0.3)
BuildRequires:  pkgconfig(dbus-1)
BuildRequires:  pkgconfig(x11)
BuildRequires:  pkgconfig(xext)
BuildRequires:  pkgconfig(xfixes)

Recommends:     xdg-desktop-portal
Suggests:       ffmpeg

%description
Record a region of the screen as an animated GIF, or as APNG, WebM or MP4
with ffmpeg. Works on Wayland through layer-shell and xdg-desktop-portal
screencasting, and on X11.

%prep
%setup -q -c -T
cp -a %{_sourcedir}/. .

%build
%cmake -G Ninja -DGIFREC_VERSION=%{app_version}
%cmake_build

%install
%cmake_install
# the license goes to /usr/share/licenses through %%license instead
rm -f %{buildroot}%{_docdir}/%{name}/LICENSE

%files
%license LICENSE
%doc README.md
%{_bindir}/gif-recorder
%{_datadir}/applications/gif-recorder.desktop
%{_datadir}/icons/hicolor/scalable/apps/gif-recorder.svg

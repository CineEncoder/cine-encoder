Summary:    Desktop video and audio encoder
Name:       cine-encoder
Version:    5.0.0
Release:    1%{?dist}
License:    GPL-3.0-or-later
URL:        https://github.com/CineEncoder/%{name}
Source0:    %{name}-%{version}.tar.xz

BuildRequires: gcc-c++, cmake >= 3.16, make, gtk3-devel >= 3.22, pkgconf-pkg-config, ffmpeg-devel >= 5.1
BuildRequires: gstreamer1-devel >= 1.10, gstreamer1-plugins-base-devel >= 1.10
Requires: gtk3 >= 3.22, ffmpeg-libs >= 5.1
Requires: gstreamer1-plugins-base >= 1.10, gstreamer1-plugins-good, gstreamer1-libav

%description
Cine Encoder converts video and audio with FFmpeg. Its GTK interface supports
batch encoding, customizable presets, and hardware acceleration.

%prep
%autosetup

%build
%cmake -DBUILD_TESTING=OFF -DFFMPEG_ROOT=
%cmake_build

%install
%cmake_install

%files
%doc docs/ABOUT
%license LICENSE
%{_bindir}/cine_encoder
%{_datadir}/applications/cine-encoder.desktop
%{_datadir}/icons/hicolor/64x64/apps/cine-encoder.png
%{_datadir}/icons/hicolor/scalable/apps/cine-encoder.svg

%changelog
* Sat Apr 15 2023 Cine Encoder <depositmail@rambler.ru>
- Initial package for CentOS.

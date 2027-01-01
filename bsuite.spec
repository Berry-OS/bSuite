%{!?build_date:%global build_date %(TZ=Asia/Tokyo date +%Y%m%d)}
Name:           bsuite
Version:        %{build_date}
Release:        b1
Summary:        Nine desktop editors and an EPUB reader in one multicall executable
License:        MPL-2.0 AND OFL-1.1 AND CC0-1.0
Source0:        %{name}-%{version}.tar

BuildRequires:  gcc
BuildRequires:  binutils
BuildRequires:  make
BuildRequires:  desktop-file-utils
BuildRequires:  shared-mime-info
# The distro file triggers refresh both databases on install and removal.
Requires:       desktop-file-utils
Requires:       shared-mime-info
BuildRequires:  pkgconfig(glfw3)
BuildRequires:  pkgconfig(gl)

%description
bSuite provides b3D, bCad, bDesign, bEpub, bIllust, bPdf, bPhoto, bPre, bSheet and bWord.
Run bsuite --list to list the applications, or launch them by name.

%prep
%autosetup -p1

%build
# Localize each app's private symbols before the final link.
%make_build bsuite CFLAGS="-Os -fPIE -fno-lto"

%install
%{__make} install-bsuite DESTDIR=%{buildroot} BINDIR=%{_bindir} DATADIR=%{_datadir}
desktop-file-validate %{buildroot}%{_datadir}/applications/*.desktop

%check
%{__make} check-bsuite check-desktop
for app in $(./bsuite --list); do
  cmd=$(echo "$app" | tr A-Z a-z)
  for alias in "$app" "$cmd"; do
    if [ "$app" = bPdf ]; then
      %{buildroot}%{_bindir}/"$alias" list >/dev/null
    else
      %{buildroot}%{_bindir}/"$alias" --help >/dev/null
    fi
  done
done

%files
%doc README.md
%license luna-ui/LICENSE bDesign/data/LICENSE.txt
%{_bindir}/bsuite
%{_bindir}/b3[Dd]
%{_bindir}/b[Cc]ad
%{_bindir}/b[Dd]esign
%{_bindir}/b[Ee]pub
%{_bindir}/b[Ii]llust
%{_bindir}/b[Pp]df
%{_bindir}/b[Pp]hoto
%{_bindir}/b[Pp]re
%{_bindir}/b[Ss]heet
%{_bindir}/b[Ww]ord
%{_datadir}/applications/*.desktop
%{_datadir}/mime/packages/bsuite.xml
%{_datadir}/templates/Excel.xlsx
%{_datadir}/templates/PowerPoint.pptx
%{_datadir}/templates/Word.docx
%{_datadir}/bdesign/
%{_datadir}/fonts/luna/

%changelog
* Thu Dec 31 2026 bSuite maintainers - 20261231-b1
- Add bEpub, an EPUB reader with vertical text, search, markers and notes.

* Thu Dec 24 2026 bSuite maintainers - 20261224-b2
- Register the seven desktop editors and their supported document formats.
- Add bCad, a parametric 3D CAD editor.
- Add b3D, a modelling, animation and rendering editor with a Python interface like Blender's.

* Thu Dec 24 2026 bSuite maintainers - 20261224-b1
- Package the seven Linux applications as one multicall executable.

# Cropo Windows installer

Build with Python 3.10 or later and Inno Setup 6.7.3. Start with the clean Windows x64 ZIP for this release. Verify its SHA-256 against the release record before building.

```powershell
py -3 framecap/installer/build-setup.py release/v0.5.9.1/Cropo-0.5.9.1-Windows-x64.zip --iscc "C:\Program Files (x86)\Inno Setup 6\ISCC.exe"
```

The builder checks the version and executable digest in `build-info.json`, requires the recording and translation runtimes and rejects user data. It writes the Setup EXE next to the portable ZIP. The English messages ship with Inno Setup. The builder checks the Simplified Chinese translation from [Inno Setup 6.7.3](https://github.com/jrsoftware/issrc/blob/is-6_7_3/Files/Languages/Unofficial/ChineseSimplified.isl) against a pinned digest. Pass `--chinese path/to/ChineseSimplified.isl` for an offline build.

## Updates

Keep the same AppId across releases. Setup installs for the current user and reuses the last registered directory. On first install it looks for a matching portable Cropo 0.5.9 on the desktop, then falls back to the user's local Programs directory. Users can choose an existing writable portable folder during the first install.

Close Cropo and back up the complete `data` folder before updating. Install only the release payload. Never add a wildcard deletion of the installation directory. The uninstaller should leave user settings and history intact. Include the installer, portable archive and application source archive in the release checksums. Keep earlier releases and tags available.

For release testing, verify first install, an in-place upgrade, a second launch, shortcut targets and uninstall with synthetic data in a separate Windows account. Compare the settings, history and original image digests across the upgrade. Testing extracted files alone does not verify Windows registration or wizard behavior.

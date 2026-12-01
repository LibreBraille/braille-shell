# Braille Shell

A terminal on the braille display for Bread devices: Braille Reader 2.6 and NLS eReader 3.0.1/3.1.0. It is in the main menu's "development tools" folder.

- `source/`: the device app, built against the Bread app runtime (`app.h` from [bread-sdk](https://github.com/LibreBraille/bread-sdk)).
- `engine/`: the terminal session, input and runtime adapter.
- `standalone/`: a frontend that talks to the firmware over D-Bus directly, used by the host tests.
- `vendor/`: libvterm 0.3.3.

`sh test.sh` runs the host tests (needs gcc, pkg-config, libdbus-1-dev and dbus-daemon). [Cellshock](https://github.com/LibreBraille/cellshock) builds the device app and runs `package_app.py` to write the package.

# Live Remote launcher

The MPC plugin that starts Live Remote (the MPC as a remote for Ableton Live). Load it as an insert effect on any
track and switch **Start** on: the MPC app makes way for Live Remote and comes back when you choose
Home > Exit Live Remote. Audio passes through untouched; opening a project never starts it by itself.

The installer (`install/`, see `docs/install.md`) builds it and puts it on the MPC's SD card or USB drive.

## Build

From the repository root, with the MPC Plugin SDK submodule (`sdk/`) checked out:

```
python3 sdk/tools/build.py "launcher/Live Remote"
```

`install/build.sh` runs this for you.

## Layout

- `plugin.json`: the manifest (name, manufacturer, uid). The `uid` must match the C++ `uniqueId`; the name and
  manufacturer must match `PluginInfo` in the source, or the MPC does not find the plugin's UI.
- `src/LiveRemote.cpp`: the plugin (parameters and pass-through audio).
- `ui.json`: the parameters the MPC's screen shows.
- `build/`: build output (the deployable `TheGreatElemonade - VST - Live Remote` folder).

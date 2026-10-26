# QindaHear

Source of truth: `qinda:~/git/QindaHear.git`; working checkout on qinda:
`~/work_SPaC3/QindaHear`. Preserve edits and synchronize commits with the hub.
Laptop working copies must fetch/fast-forward before work and push completed work
to qinda. Do not launch delegated agents or model workers without a fresh direct
user request for that particular work.

Install all software and integration files through Portage. Package in
`app-accessibility/qindahear` in QindaGentoo. No copying built binaries into the
home directory or `/usr`. Development builds and tests may run in `build/`.

Never override system MAKEOPTS. Read `portageq envvar MAKEOPTS` and use equivalent
job/load limits for a direct Ninja build. Portage inherits configuration unchanged.
Only an explicit user instruction can authorize different limits.

Monitoring starts stopped. Never silently switch selected devices to defaults.
Keep output volume and the sample-peak ceiling active during original comparison.
Live integration probes must mute output unless the user requests listening.
Do not record or transmit microphone audio. Tests must not change real user settings.

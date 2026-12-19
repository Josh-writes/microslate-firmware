# FreeInk SDK for MicroSlate

`freeink-sdk` is a submodule pointing at `Josh-writes/freeink-sdk`, branch `ms-typing`: upstream
`Free-Ink/freeink-sdk` `main` plus MicroSlate's typing refresh (the quick Fast and Clean waveforms for the
Sticky, X4 Pro, X4 Classic and E1001 screens), which is not upstream yet. MicroSlate 3.0.5 used upstream `main`
directly; its E1001 support was merged upstream as Free-Ink/freeink-sdk#224.

This FreeInk also drives the newer Sticky's SSD2677 screen (detected at boot). MicroSlate 3.0.4
and earlier used the old fork branch `Josh-writes/freeink-sdk` `microslate-e1001`.

A normal clone builds every device:

    git clone --recursive <this repository>

To take a newer SDK: in `freeink-sdk`, merge the wanted upstream `main` commit into `ms-typing`,
build and device-test, push `ms-typing` to the fork, then commit the new submodule pointer here.

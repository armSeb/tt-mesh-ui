# MeshCore companion over UART / Compagnon MeshCore en UART

`0001-companion_radio-hardware-UART-companion-on-nRF52-Ser.patch` applies to MeshCore
(github.com/meshcore-dev/MeshCore, 0ec9083, v1.19.0) and adds a hardware UART to the serial companion
firmware for the Pro Micro nRF52840. `0002-*.patch` adds the CLI commands `get ble` and
`set ble on|off` (Bluetooth at run time, not saved, back on by itself 12 h after `set ble off`),
which tt-mesh-ui uses to turn the radio's Bluetooth off during deep sleep, and `start dfu` (restart
into the bootloader's Bluetooth OTA mode: send the build's `firmware.zip` with nRF DFU / nRF Connect). Like MeshCore, these patches are under the MIT licence.

Le patch s'applique à MeshCore (0ec9083, v1.19.0) et ajoute un UART matériel au firmware compagnon
série du Pro Micro nRF52840. `0002-*.patch` ajoute les commandes CLI `get ble` et `set ble on|off`
(Bluetooth à chaud, non enregistré, rallumé tout seul 12 h après `set ble off`), dont tt-mesh-ui se
sert pour couper le Bluetooth de la radio pendant la veille profonde, et `start dfu` (redémarrage dans
le mode OTA Bluetooth du bootloader : envoyer le `firmware.zip` de la compilation avec nRF DFU / nRF Connect). Comme MeshCore, ces patches sont sous licence MIT.

Build, wiring / compilation, câblage: [docs/meshcore.md](../docs/meshcore.md) · [docs/meshcore.fr.md](../docs/meshcore.fr.md)

# MeshCore companion over UART / Compagnon MeshCore en UART

`0001-companion_radio-hardware-UART-companion-on-nRF52-Ser.patch` applies to MeshCore
(github.com/meshcore-dev/MeshCore, 0ec9083, v1.19.0) and adds a hardware UART to the serial companion
firmware for the Pro Micro nRF52840. `0002-*.patch` adds the CLI commands `get ble` and
`set ble on|off` (Bluetooth at run time, not saved), which tt-mesh-ui uses to turn the radio's
Bluetooth off during deep sleep. Like MeshCore, these patches are under the MIT licence.

Le patch s'applique à MeshCore (0ec9083, v1.19.0) et ajoute un UART matériel au firmware compagnon
série du Pro Micro nRF52840. `0002-*.patch` ajoute les commandes CLI `get ble` et `set ble on|off`
(Bluetooth à chaud, non enregistré), dont tt-mesh-ui se sert pour couper le Bluetooth de la radio
pendant la veille profonde. Comme MeshCore, ces patches sont sous licence MIT.

Build, wiring / compilation, câblage: [docs/meshcore.md](../docs/meshcore.md) · [docs/meshcore.fr.md](../docs/meshcore.fr.md)

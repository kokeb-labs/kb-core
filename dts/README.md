# Devicetree bindings

Generic bindings of kb-core, in the Zephyr binding format with the `kb,` vendor prefix
([ADR-0034](../docs/adr/ADR-0034-devicetree-board-description.md)). They are drafts. `kb dt gen` reads
`kb,memory-region` nodes (`reg`, `kb,region-name`, `kb,cache`, `kb,dma-capable`, `kb,domains`) and `kb,owner` for the
capability header ([devicetree capabilities](../docs/design/dt-capabilities.md)); no command validates a tree against
the bindings yet.

| Binding | What it describes |
| --- | --- |
| [`bindings/connector/kb,connector.yaml`](bindings/connector/kb,connector.yaml) | A board connector that shields plug into: pin map, labelled buses, numbering of two-part connectors |
| [`bindings/memory/kb,memory-region.yaml`](bindings/memory/kb,memory-region.yaml) | A memory region with its cache policy and the DMA masters that reach it |
| [`bindings/gpio/kb,gpio-pins.yaml`](bindings/gpio/kb,gpio-pins.yaml) | Pins of no enabled peripheral: plain GPIOs and signals of a peripheral the variant leaves off |
| [`bindings/middleware/kb,middleware.yaml`](bindings/middleware/kb,middleware.yaml) | A software component the vendor tool sets up (RTOS, network or USB stack), with its owner domain |
| [`bindings/base/kb-device.yaml`](bindings/base/kb-device.yaml) | Include file: `kb,owner`, `kb,evidence`, `kb,dedicated-pins` for any peripheral or device node |

kb-core holds only generic bindings. A chip's binding ships with its driver; a connector family with the BSP or board
repository that defines it; a product connector with the product. No binding here names a board or a product.

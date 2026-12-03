# Devicetree bindings

Generic bindings of kb-core, in the Zephyr binding format with the `kb,` vendor prefix
([ADR-0034](../docs/adr/ADR-0034-devicetree-board-description.md)). They are drafts: no `kb dt` command reads them
yet.

| Binding | What it describes |
| --- | --- |
| [`bindings/connector/kb,connector.yaml`](bindings/connector/kb,connector.yaml) | A board connector that shields plug into: pin map and labelled buses |
| [`bindings/memory/kb,memory-region.yaml`](bindings/memory/kb,memory-region.yaml) | A memory region with its cache policy and the DMA masters that reach it |

kb-core holds only generic bindings. A chip's binding ships with its driver; a connector family with the BSP or board
repository that defines it; a product connector with the product. No binding here names a board or a product.

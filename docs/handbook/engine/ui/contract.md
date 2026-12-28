---
kind: header
---

[Engine](../../engine.md) → [Ui](../ui.md)

# contract.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/ui/contract.h` |
| C++ guides | [Documents and registries](guides/documents-and-registries.md), [UI](guides/index.md) |

<p>A document&#x27;s <code><a href="contract/contract.html">contract</a></code>: its name (the generated C# class), its members by member index, and its hash.</p>

## Structs

| File | Description |
|---|---|
| [`contract`](contract/contract.md) | A document&#x27;s <code><a href="contract/contract.html">contract</a></code>: its name (the generated C# class), its members by member index, and its hash. |
| [`contract_ancestor`](contract/contract-ancestor.md) | A <code><a href="contract/contract.html">contract</a></code> a widget&#x27;s extends: its hash and how many members of each sort it has. In the derived <code><a href="contract/contract.html">contract</a></code> they come first among the members of their sort. |
| [`contract_element`](contract/contract-element.md) | One exposed element: a node of the document Game code reaches under this name (<code>ui_runtime::find_element</code>). |
| [`contract_event`](contract/contract-event.md) | One exposed event the document emits (it carries no payload in this version of the engine). |
| [`contract_property`](contract/contract-property.md) | One exposed property: its stable id, its name, the kind it stores and who may write it. |

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

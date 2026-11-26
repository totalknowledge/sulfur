---
name: wardrobe-storage-invariants
description: apply when working with wardrobe storage hierarchy, tenant isolation, drawer execution boundaries, tenantability inheritance, or physical storage format. enforces the wardrobe → bay → drawer → record model and ensures tenant isolation rules are not violated across operations.
---

# Wardrobe Storage Invariants

## Storage Hierarchy

The public storage hierarchy is:

```
Wardrobe
→ Bay
→ Drawer
→ Record
```

Execution always occurs at the drawer level.

---

## Tenantability

Tenant support is defined at the drawer boundary.

Every drawer is either:

- tenant-enabled
- non-tenant

This is an explicit storage characteristic.

---

## Inherited Tenantability

A Wardrobe or Bay may be declared tenant-enabled.

This acts as the default for contained drawers.

Individual drawers may explicitly override that inherited setting.

Inheritance exists only as a configuration convenience.

Execution always resolves to the drawer's effective tenant setting.

---

## Drawer Execution

Queries, mutations, inspection, counting, cleaning, backup, and restore ultimately execute against one or more drawers.

Wardrobes and Bays are coordination boundaries.

Drawers are execution boundaries.

---

## Tenant Isolation

Tenant-enabled drawers isolate tenant data.

Operations executed within a tenant context must not cross tenant boundaries unless explicitly designed to do so.

Non-tenant drawers ignore tenant context.

---

## Storage Files

The physical storage format is an implementation detail.

Different drawer types or storage engines may organize data differently provided they preserve identical public behavior.

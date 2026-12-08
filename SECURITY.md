# Data protection

Inventory and audit exports write locally to a newly created output folder. The final JSON manifest indicates that report streams closed successfully. Treat output without its final manifest as incomplete. The inventory reports scan coverage separately.

Report paths and audit manifests can contain personal data. Share the summary or a redacted inventory after reviewing the remaining metadata. Keep customer data, inventories and credentials out of version control and CI artifacts.

The default shell disables built-in cleanup routes. Do not execute discovered files automatically. Future transfer work must verify containment, preserve source files, require explicit overwrite confirmation and report every failure.

Report vulnerabilities privately to the repository owner.

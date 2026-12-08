# Data protection

Inventory and audit exports write locally to a newly created output folder. The final JSON manifest indicates that report streams closed successfully. Treat output without its final manifest as incomplete. The inventory reports scan coverage separately.

Report paths and audit manifests can contain personal data. Share the summary or a redacted inventory after reviewing the remaining metadata. Keep customer data, inventories and credentials out of version control and CI artifacts.

The desktop application has no cleanup, uninstall, move, or file-launch command. Report destinations must be new. Raw recovery requires a different local volume and preserves failed or cancelled output under a `.partial` filename. The app does not deploy the upstream WSL helper that deleted its temporary executable. The app continues to save preferences in its own settings store. Run `python tests/Test-SafetySurface.py` to check the production source for explicit deletion and overwrite primitives. Future transfer work must verify containment, preserve source files, require explicit overwrite confirmation and report every failure.

Report vulnerabilities privately to the repository owner.

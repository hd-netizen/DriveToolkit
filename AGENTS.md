# DriveToolkit development

- Use REQUIREMENTS.md for product requirements, ARCHITECTURE.md for current formats and boundaries, ROADMAP.md for delivery status and TESTING.md for validation gates.
- Keep the WinDirStat history, GPL notices and credits. Track downstream modifications in UPSTREAM.md.
- Reuse the native scanner, shared CItem inventory and desktop framework. Run scan work, hashing and report I/O off the UI thread.
- Keep default workflows offline and non-destructive. Transfer code must preserve originals, reject unsafe paths, prevent silent overwrites and report failures.
- Use synthetic fixtures. Keep personal paths, reports and credentials out of Git and build artifacts.
- Work directly on `master` for routine changes. State which release gates remain unverified.

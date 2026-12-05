<!-- doc-status: archived | 2026-12-05 | superseded by docs/RELEASE-PROCESS.md (zip release via scripts/build_release.sh) -->
> **ARCHIVED 2026-12-05.** The v0.5-beta1 pyz-installer runbook. The 0.1 release is packaged by `scripts/build_release.sh` and gated by `scripts/test_release_zip_install.py`; see [../RELEASE-PROCESS.md](../RELEASE-PROCESS.md).

# Cutting an MC2 release

Use promoted Windows and Linux deployments with intact `.deployed_manifest.csv` inventories. Review the loose assets, paks, and campaign permissions for redistribution before cutting the release. The builder checks the executable fingerprints and deploy hashes, scans the payload for forbidden assets, and records any campaigns omitted for missing inputs in the signed manifest and release notes.

Keep the production Ed25519 PEM private key outside the checkout and set `MC2_RELEASE_SIGNING_KEY` to its path. Keep using that key across updates so existing installers can authenticate them. The builder embeds only its public key in `mc2-setup.pyz`. Rehearsals use a separate key.

Run with Python 3.14 and `cryptography`, using a new output directory:

```sh
python scripts/make_release_manifest.py --source WINDOWS_DEPLOY --linux-source LINUX_DEPLOY --out RELEASE_OUT --version v0.5-beta1
```

Each output folder corresponds to its own immutable GitHub release tag, `v0.5-beta1-windows` or `v0.5-beta1-linux`. This keeps the same flat asset names on both platforms. Each part is at most 1.9 GiB, and the game executable has its own part so an executable-only update downloads independently. Rehearse both folders over loopback and smoke the fresh installs before publication.

Players download `mc2-setup.pyz` from the platform release and run it with Python 3.11 or later and `cryptography`:

```sh
python mc2-setup.pyz install MC2_DIR https://github.com/OWNER/REPO/releases/download/v0.5-beta1-linux
```

The installer verifies the signed inventory and part hashes before replacing files. Run `update` with the next platform release URL, `repair` with the current URL, or `verify` and `rollback` with the install directory. Close the game before changing its installation.

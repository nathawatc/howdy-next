---
name: update-translations
description: Update and validate PAM gettext catalogs. Use when editing translatable PAM strings, POTFILES, LINGUAS, or .po files.
---

# Update PAM Translations

Run from the repository root with GNU gettext installed, including `msgmerge` for updates.
Check `git status --short` first.
`howdy-update-po` rewrites every listed catalog without backups. Preserve existing edits.

1. In `src/pam/po/POTFILES`, list each source with extractable `Translate()` messages once,
   relative to `src/pam/`. Add or remove `LINGUAS` entries and matching `<locale>.po` files
   together before configuring.

2. Merge the current messages. For extraction alone, replace `howdy-update-po` with `howdy-pot`.
   Never stage the generated `src/pam/po/howdy.pot`.

   ```sh
   cmake --preset release -DHOWDY_WARNINGS_AS_ERRORS=ON
   cmake --build --preset release --target howdy-update-po --parallel "$(nproc)"
   ```

3. Translate new messages and review fuzzy matches before clearing their flags. Check each
   catalog's statistics. `pam-translation-catalogs` checks active message IDs but accepts fuzzy
   and untranslated entries. Report any that remain instead of claiming a complete translation.

   ```sh
   for po in src/pam/po/*.po; do
     printf '%s\n' "$po"
     msgfmt --check --statistics -o /dev/null "$po" || exit 1
   done
   ```

4. Compile the `.mo` files and require the catalog test to pass:

   ```sh
   cmake --build --preset release --target codegen --parallel "$(nproc)"
   ctest --preset release -R '^pam-translation-catalogs$'
   ```

5. Review `git diff -- src/pam/po` and new files against the starting tree. Keep only intended
   catalog changes. Follow [verify-changes](../verify-changes/SKILL.md) for the full Debug run and
   the `pam-status-mapping-thai` locale prerequisite.

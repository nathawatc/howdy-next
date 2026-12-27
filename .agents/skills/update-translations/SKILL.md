---
name: update-translations
description: Update and validate PAM gettext catalogs. Use when editing translatable PAM strings, POTFILES, LINGUAS, or .po files.
---

# Update PAM Translations

Keep `src/pam/po/POTFILES`, `src/pam/po/LINGUAS`, and `src/pam/po/*.po` aligned whenever
translatable PAM messages change (`Translate(...)` calls).

## Steps

1. **Sync catalog lists** — if you added or moved a source file calling `Translate(...)`, update
   `src/pam/po/POTFILES`. If you added a locale, list it in `src/pam/po/LINGUAS` and create
   `src/pam/po/<locale>.po`.

2. **Merge `.po` catalogs** — `howdy-update-po` already extracts the template. Use `howdy-pot`
   alone for extraction without merging.

   ```sh
   cmake --preset release -DHOWDY_WARNINGS_AS_ERRORS=ON

   cmake --build --preset release --target howdy-update-po --parallel "$(nproc)"
   ```

3. **Edit translations** — update new or fuzzy entries in `src/pam/po/*.po`. Keep `src/pam/po/howdy.pot`
   untracked (it is generated and gitignored).

4. **Compile and validate catalogs**:

   ```sh
   cmake --build --preset release --target codegen --parallel "$(nproc)"
   ctest --preset release --no-tests=error -R '^pam-translation-catalogs$'
   ```

   Follow [verify-changes](../verify-changes/SKILL.md) for the `pam-status-mapping-thai` locale
   prerequisite and full Debug run.

## Done Criteria

- `codegen` builds every `.mo` catalog without `msgfmt --check` errors.
- `pam-translation-catalogs` passes with 0 failures.
- Compared with the starting tree, catalog updates change only the intended `POTFILES`, `LINGUAS`,
  and `*.po` entries. Leave source edits and unrelated work intact; never stage `howdy.pot`.

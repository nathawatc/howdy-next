---
name: update-translations
description: Update and validate PAM gettext catalogs. Use when editing translatable PAM strings or .po files.
---

# Update PAM Translations

The catalogs in `crates/pam/po` serve the `howdy-next` domain. Edit them by hand and keep the
message list in `catalogs_translate_every_message` current. Then run
`msgfmt --check --statistics -o /dev/null` on each file and `cargo test -p howdy-next-pam`.
Report fuzzy and untranslated entries instead of claiming a complete translation.

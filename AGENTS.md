This is a Blood package (`package.blood` + `.blood` files).
Run `blood guide` for syntax/laws, `blood guide std` for typed stdlib signatures, and `blood guide list` for all topics.
Run `./scripts/blood.sh check` and `./scripts/blood.sh test` after edits (both auto-sync disk). The wrapper finds a local Clang and sets `BLOOD_CC`.

## UI anti-slop rules

- Refresh controls are icon buttons (`ghost_icon_btn`, `secondary_icon_btn`, or `primary_icon_btn`) using `app.icons.refresh`, never text buttons labelled "Refresh". `ui_tests.blood` guards this.

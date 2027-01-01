# AVOPS2 BIOS Visual Regression

The BIOS visual test runs the real AVOPS2 headless emulator with the configured
PS2 BIOS. The public AVOPS2 repository does **not** contain the BIOS image.

## Keep the BIOS private

1. Create a **private** repository for a BIOS image you are authorized to use.
2. Put the file `ps2-0230a-20080220.bin` at the root of that private repository.
3. In AVOPS2, open **Settings → Secrets and variables → Actions**.
4. Add this repository variable:

   - Name: `BIOS_REPOSITORY`
   - Value: `owner/private-bios-repository`

5. Add this repository secret:

   - Name: `BIOS_REPO_TOKEN`
   - Value: a fine-grained token with **Contents: Read-only** access to that
     private BIOS repository only.

The workflow checks out that private repository at run time, verifies the BIOS
SHA-256, copies it to the runner's temporary directory, and never uploads the
BIOS file as an artifact. The AVOPS2 repository stores only the workflow,
test script, and screenshot hashes.

The currently pinned input file has SHA-256:

```text
f609ed1ca62437519828cdd824b5ea79417fd756e71a4178443483e3781fedd2
```

A different BIOS image intentionally fails this pinned test until the test
configuration and baseline are reviewed together.

## Run it

Open **Actions → AVOPS2 BIOS Visual Regression → Run workflow**. The default
run emulates 600 BIOS frames and captures frames 1, 60, 120, 240, 360, and 600.
The build uses **Software GS** and does not require Vulkan or Qt.

Pull requests from forks do not receive repository secrets, so their normal
build and CTest checks still run but the BIOS-specific part is skipped.

## First run and approved baseline

The first successful BIOS run is a capture-only bootstrap because the
repository does not yet have an approved screenshot baseline. Download the
`avops2-bios-visual-...` artifact and review its PPM screenshots. If they are
the expected BIOS output, copy `visual-baseline-candidate.json` into:

```text
.github/visual-baselines/ps2-0230a-20080220.json
```

Commit that JSON file after reviewing the images. Subsequent runs compare the
same BIOS and frame checkpoints against the approved hashes and fail if any
checkpoint changes. Screenshot images themselves are kept as short-lived
workflow artifacts, not committed to the public repository.

This is an exact-hash regression gate on a fixed Ubuntu runner. If an intentional
rendering change occurs, review the new screenshots and approve an updated
baseline through a normal source change.

# Contributing to XXCL

Contributions are welcome. XXCL is licensed under the GNU General Public License v3.0. By opening a pull request you agree that your contribution is released under the same license ([LICENSE](LICENSE)).

## Before you start

- Open an issue first for anything larger than a small fix, so the approach can be agreed on.
- Build and run the tests as described in the [README](README.md). Every pull request must keep `ctest` green.

## Rules

- **No game content.** Never commit XBE files, ISOs, BIOS/kernel images, saves, screenshots of games or memory dumps.
- **No per-game hacks.** Implement kernel and device behaviour through the shared interfaces. Do not branch on a title name, title ID, file name or an observed guest address.
- **Test what you add.** New kernel exports, opcodes or device behaviour get a contract test under `xbe-inspect/tests` built from constructed memory or a generated XBE.
- **Keep the architecture.** Read [PROJECT_ARCHITECTURE.md](PROJECT_ARCHITECTURE.md). Respect the invariants listed in [SESSION_HANDOFF.md](SESSION_HANDOFF.md).
- Keep commits focused and use conventional prefixes (`feat:`, `fix:`, `docs:`, `chore:`).

Documentation may be written in English or Turkish.

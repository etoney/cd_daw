# Crucible's Overlord

The MCP server that lets Claude (or another app that speaks MCP) run **CDMC Crucible**. Crucible's installer puts
it on your computer, sets up its own Python and libraries, and adds it to the Claude app's settings as
`crucible`, so Crucible works with Claude on its own: no Mix System, no other DAW.

Claude reaches Crucible through it over Castle Danger Link (127.0.0.1:47391; commands are signed, see `linklock.py`): the whole session, stems, chains,
references, versions, renders and measurements, and the MIX / REFINE / MASTER buttons (`daw_stage`).
Crucible has to be open.

- Mac: `/Library/Application Support/Castle Danger/Crucible Overlord`, started by `bin/crucible-overlord-mcp`
  (`--setup`, `--check`); its Python and libraries in `~/Library/Application Support/Castle Danger/Crucible Overlord`.
  The installer's log: `/Library/Logs/CDMC Crucible.log`.
- Windows: `C:\Program Files\Castle Danger Music Company\CDMC Crucible\Overlord`, managed by `bin\overlord.ps1`
  (`-Setup`, `-Check`, `-Connect`, `-Disconnect`); its Python and libraries in
  `%LOCALAPPDATA%\Castle Danger\Crucible Overlord`.

After installing, quit and reopen Claude. Without internet during the install, the first start finishes the setup.

For development: `pip install ./overlord pytest`, then `cd overlord && python -m pytest -q tests`
(`CD_DAW_TESTS=<path to DawTests>` also runs the end-to-end test against a real Crucible).
It started as the Crucible part of the Mix System's Overlord (cd_mix_system); the two are separate now.

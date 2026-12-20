// Adds Crucible's Overlord as "crucible", as this user, to the Claude app's MCP servers (claude_desktop_config.json)
// and to Claude Code's own list (~/.claude.json, user scope: the desktop app's Code view and the claude command).
// Keeps every other server and setting (the Mix System's "overlord" too) and saves a copy of each file first.
// Usage: osascript -l JavaScript connect-claude.js <command>
ObjC.import('Foundation');
function addTo(path, entry) {
  const fm = $.NSFileManager.defaultManager;
  let cfg = {};
  if (fm.fileExistsAtPath($(path))) {
    const text = $.NSString.stringWithContentsOfFileEncodingError($(path), $.NSUTF8StringEncoding, $()).js || '';
    if (text.trim()) {
      try { cfg = JSON.parse(text); }
      catch (e) { return 'SKIPPED: ' + path + ' is not valid JSON, so it was left alone'; }
    }
    const backup = path + '.before-crucible';
    if (!fm.fileExistsAtPath($(backup)))
      $(text).writeToFileAtomicallyEncodingError($(backup), true, $.NSUTF8StringEncoding, $());
  }
  if (typeof cfg !== 'object' || cfg === null || Array.isArray(cfg)) return 'SKIPPED: ' + path + " isn't a JSON object";
  if (typeof cfg.mcpServers !== 'object' || cfg.mcpServers === null) cfg.mcpServers = {};
  const had = !!cfg.mcpServers.crucible;
  cfg.mcpServers.crucible = entry;
  $(JSON.stringify(cfg, null, 2) + '\n').writeToFileAtomicallyEncodingError($(path), true, $.NSUTF8StringEncoding, $());
  return (had ? 'Crucible updated in ' : 'Crucible added to ') + path;
}
function run(argv) {
  const cmd = argv[0];
  const code = addTo($.NSHomeDirectory().js + '/.claude.json', { type: 'stdio', command: cmd, args: [] });
  const fm = $.NSFileManager.defaultManager;
  const dir = $.NSHomeDirectory().js + '/Library/Application Support/Claude';
  const path = dir + '/claude_desktop_config.json';
  fm.createDirectoryAtPathWithIntermediateDirectoriesAttributesError($(dir), true, $(), $());
  let cfg = {};
  if (fm.fileExistsAtPath($(path))) {
    const text = $.NSString.stringWithContentsOfFileEncodingError($(path), $.NSUTF8StringEncoding, $()).js || '';
    if (text.trim()) {
      try { cfg = JSON.parse(text); }
      catch (e) { return 'SKIPPED: claude_desktop_config.json is not valid JSON, so it was left alone'; }
    }
    const backup = path + '.before-crucible';
    if (!fm.fileExistsAtPath($(backup)))
      $(text).writeToFileAtomicallyEncodingError($(backup), true, $.NSUTF8StringEncoding, $());
  }
  if (typeof cfg !== 'object' || cfg === null || Array.isArray(cfg)) cfg = {};
  if (typeof cfg.mcpServers !== 'object' || cfg.mcpServers === null) cfg.mcpServers = {};
  const had = !!cfg.mcpServers.crucible;
  cfg.mcpServers.crucible = { command: cmd, args: [] };
  $(JSON.stringify(cfg, null, 2) + '\n').writeToFileAtomicallyEncodingError($(path), true, $.NSUTF8StringEncoding, $());
  return (had ? 'Crucible entry updated' : 'Crucible entry added') + '; ' + code;
}

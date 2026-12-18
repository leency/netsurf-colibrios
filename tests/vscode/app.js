/* VS Code shell around Monaco for NetSurf/ColibriOS.
 *
 * Two file-system backends:
 *   NativeFS  window.__nsFsList/__nsFsRead/__nsFsWrite/__nsFsDialog from
 *             Window.bnd -- real files on /hd0, /sys, ... The bridge only
 *             exists for a file:-origin page.
 *   MemFS     an in-memory tree seeded from sample.js, kept in localStorage.
 *             What a host browser gets, and what the guest gets from a
 *             binary without the bridge -- so the page is never dead.
 *
 * Workers: real ones, each on its own ColibriOS thread (the TypeScript
 * service alone is ~35 s of CPU). Where the port has no threaded Worker,
 * getWorker throws and Monaco falls back to running the worker code on the
 * main thread -- only a synchronous throw triggers that fallback.
 *
 * Written ES5-style on purpose: it is the thing that has to run for the
 * errors of everything else to be seen.
 */
(function () {
'use strict';

function $(id) { return document.getElementById(id); }

var BIG_FILE = 4 * 1024 * 1024;

/* ---------------------------------------------------------------- errors */
var errBody = $('errors-body');
function showError(msg) {
  try {
    $('errors').hidden = false;
    errBody.textContent += msg + '\n';
    errBody.scrollTop = errBody.scrollHeight;
  } catch (e) { /* the panel itself is gone */ }
  if (window.console && console.error) console.error(msg);
}
window.addEventListener('error', function (e) {
  showError((e.message || 'error') + (e.filename ? '  @ ' + e.filename.replace(/^.*\//, '') + ':' + e.lineno : ''));
});
window.addEventListener('unhandledrejection', function (e) {
  var r = e.reason;
  showError('unhandled rejection: ' + (r && r.stack ? r.stack : r));
});
$('errors-close').onclick = function () { $('errors').hidden = true; };

function splash(msg) { var m = $('splash-msg'); if (m) m.textContent = msg; }

/* ------------------------------------------------------------ path utils */
function basename(p) { var i = p.lastIndexOf('/'); return i < 0 ? p : p.slice(i + 1); }
function dirname(p) {
  var i = p.lastIndexOf('/');
  if (i < 0) return '';
  if (i === 0) return '/';
  return p.slice(0, i);
}
function join(dir, name) { return dir === '/' ? '/' + name : dir.replace(/\/+$/, '') + '/' + name; }

/* ------------------------------------------------------------- backends */
function NativeFS() { this.name = 'ColibriOS'; }
NativeFS.prototype.list = function (path) { return window.__nsFsList(path); };
NativeFS.prototype.read = function (path) { return window.__nsFsRead(path); };
NativeFS.prototype.write = function (path, text) { return !!window.__nsFsWrite(path, text); };
NativeFS.prototype.dialog = function (mode) { return window.__nsFsDialog(mode); };
/* window.prompt() cannot ask in this port (it answers null), so a new
 * file's name comes from the system save dialog. */
NativeFS.prototype.newPath = function () { return window.__nsFsDialog('save'); };

function MemFS() {
  this.name = 'in-memory workspace';
  this.files = null;
  try {
    var s = localStorage.getItem('vscode.memfs');
    if (s) this.files = JSON.parse(s);
  } catch (e) { /* no storage: the seed is fine */ }
  if (!this.files) {
    this.files = {};
    var seed = window.VSCODE_SAMPLE || {};
    for (var k in seed) if (Object.prototype.hasOwnProperty.call(seed, k)) this.files['/sample/' + k] = seed[k];
  }
}
MemFS.prototype._save = function () {
  try { localStorage.setItem('vscode.memfs', JSON.stringify(this.files)); } catch (e) { /* fine */ }
};
MemFS.prototype.list = function (path) {
  var pre = path === '/' ? '/' : path.replace(/\/+$/, '') + '/';
  var seen = {}, out = [], k, rest, i;
  for (k in this.files) {
    if (k.indexOf(pre) !== 0) continue;
    rest = k.slice(pre.length);
    i = rest.indexOf('/');
    if (i < 0) out.push({ name: rest, dir: false, size: this.files[k].length });
    else if (!seen[rest.slice(0, i)]) { seen[rest.slice(0, i)] = 1; out.push({ name: rest.slice(0, i), dir: true, size: 0 }); }
  }
  if (path === '/' && !seen.sample && !out.length) out.push({ name: 'sample', dir: true, size: 0 });
  return out;
};
MemFS.prototype.read = function (path) {
  return Object.prototype.hasOwnProperty.call(this.files, path) ? this.files[path] : null;
};
MemFS.prototype.write = function (path, text) { this.files[path] = text; this._save(); return true; };
MemFS.prototype.dialog = function (mode) {
  var p = window.prompt(mode === 'dir' ? 'Folder path:' : mode === 'save' ? 'Save as (full path):' : 'File path:', '/sample');
  return p ? p : null;
};
MemFS.prototype.newPath = function () {
  var name = window.prompt('New file name:', 'untitled.txt');
  return name ? (name.charAt(0) === '/' ? name : join(root, name)) : null;
};

var fs = (typeof window.__nsFsList === 'function') ? new NativeFS() : new MemFS();

/* Where the workspace starts: the sample/ directory next to this page for
 * the native backend (location.pathname is the ColibriOS path itself for a
 * file: URL), /sample in the memory tree. */
function defaultRoot() {
  if (fs instanceof MemFS) return '/sample';
  var p = decodeURIComponent(location.pathname || '');
  var d = dirname(p);
  return d ? join(d, 'sample') : '/hd0/1';
}

/* ---------------------------------------------------------------- state */
var monaco = null, editor = null;
var docs = {};          /* path -> { path, model, viewState, savedVersion } */
var order = [];         /* tab order: paths */
var active = null;      /* path */
var root = defaultRoot();
var expanded = {};      /* dir path -> true */
var entries = {};       /* dir path -> [{name,dir,size}] */
var selected = null;

/* -------------------------------------------------------------- explorer */
function sortEntries(a, b) {
  if (a.dir !== b.dir) return a.dir ? -1 : 1;
  var x = a.name.toLowerCase(), y = b.name.toLowerCase();
  return x < y ? -1 : x > y ? 1 : 0;
}
function loadDir(path) {
  var list = null;
  try { list = fs.list(path); } catch (e) { showError('list ' + path + ': ' + e); }
  if (!list) return null;
  list = list.slice().sort(sortEntries);
  entries[path] = list;
  return list;
}
function iconFor(name, dir, open) {
  if (dir) return open ? '📂' : '📁';
  var ext = name.slice(name.lastIndexOf('.') + 1).toLowerCase();
  switch (ext) {
    case 'c': case 'h': case 'cpp': case 'hpp': case 'cc': return '⚙';
    case 'js': case 'mjs': case 'ts': return 'JS';
    case 'json': return '{}';
    case 'html': case 'htm': return '<>';
    case 'css': return '#';
    case 'md': return '≡';
    case 'png': case 'jpg': case 'gif': case 'bmp': return '▣';
    case 'asm': case 's': return '≡';
    default: return '•';
  }
}
function renderTree() {
  var tree = $('tree');
  tree.textContent = '';
  $('root-name').textContent = basename(root).toUpperCase() || root;
  $('root-name').title = root;
  $('path-input').value = root;
  var list = entries[root] || loadDir(root);
  if (!list) {
    var m = document.createElement('div');
    m.className = 'tree-msg';
    m.textContent = 'Cannot read ' + root;
    tree.appendChild(m);
    return;
  }
  if (!list.length) {
    var e = document.createElement('div');
    e.className = 'tree-msg';
    e.textContent = 'empty folder';
    tree.appendChild(e);
  }
  renderLevel(tree, root, list, 0);
}
function renderLevel(container, dir, list, depth) {
  for (var i = 0; i < list.length; i++) {
    (function (ent) {
      var path = join(dir, ent.name);
      var row = document.createElement('div');
      row.className = 'row' + (path === selected ? ' sel' : '') + (docs[path] && isDirty(docs[path]) ? ' dirty' : '');
      row.style.paddingLeft = (8 + depth * 12) + 'px';
      var chev = document.createElement('span');
      chev.className = 'chev';
      chev.textContent = ent.dir ? (expanded[path] ? '▾' : '▸') : '';
      var ico = document.createElement('span');
      ico.className = 'ico';
      ico.textContent = iconFor(ent.name, ent.dir, !!expanded[path]);
      var nm = document.createElement('span');
      nm.className = 'nm';
      nm.textContent = ent.name;
      row.appendChild(chev); row.appendChild(ico); row.appendChild(nm);
      row.title = path + (ent.dir ? '' : '  (' + ent.size + ' bytes)');
      row.onclick = function () {
        selected = path;
        if (ent.dir) {
          expanded[path] = !expanded[path];
          if (expanded[path] && !entries[path]) loadDir(path);
          renderTree();
        } else {
          openFile(path);
          renderTree();
        }
      };
      container.appendChild(row);
      if (ent.dir && expanded[path]) {
        var sub = entries[path] || loadDir(path);
        if (sub) renderLevel(container, path, sub, depth + 1);
      }
    })(list[i]);
  }
}
function setRoot(path) {
  if (!path) return;
  path = path.replace(/\/+$/, '') || '/';
  entries = {};
  root = path;
  renderTree();
  status('Folder: ' + root);
}
function refresh() { entries = {}; renderTree(); }

/* --------------------------------------------------------------- editor */
var extLang = {}, fileLang = {};
function indexLanguages() {
  var langs = monaco.languages.getLanguages();
  for (var i = 0; i < langs.length; i++) {
    var l = langs[i], j;
    for (j = 0; l.extensions && j < l.extensions.length; j++) extLang[l.extensions[j].toLowerCase()] = l.id;
    for (j = 0; l.filenames && j < l.filenames.length; j++) fileLang[l.filenames[j].toLowerCase()] = l.id;
  }
  /* ColibriOS has a lot of assembler; Monaco has no FASM but 'mips' is
   * the nearest highlighter it ships and '.asm'/'.inc' are worth colouring. */
  if (!extLang['.asm']) extLang['.asm'] = 'mips';
  if (!extLang['.inc']) extLang['.inc'] = 'mips';
}
function langFor(path) {
  var name = basename(path).toLowerCase();
  if (fileLang[name]) return fileLang[name];
  var i = name.lastIndexOf('.');
  if (i >= 0 && extLang[name.slice(i)]) return extLang[name.slice(i)];
  return 'plaintext';
}
function langLabel(id) {
  var langs = monaco.languages.getLanguages();
  for (var i = 0; i < langs.length; i++) if (langs[i].id === id) return langs[i].aliases && langs[i].aliases[0] || id;
  return id;
}

function isDirty(d) { return d.model.getAlternativeVersionId() !== d.savedVersion; }

function openFile(path) {
  if (docs[path]) { activate(path); return; }
  var text = null;
  try { text = fs.read(path); } catch (e) { showError('read ' + path + ': ' + e); }
  if (text === null || text === undefined) { status('Cannot read ' + path); return; }
  if (text.indexOf('\u0000') >= 0) { status(basename(path) + ' is a binary file'); return; }
  if (text.length > BIG_FILE) { status(basename(path) + ' is too big (' + text.length + ' chars)'); return; }
  var model = monaco.editor.createModel(text, langFor(path), monaco.Uri.file(path));
  var d = { path: path, model: model, viewState: null, savedVersion: model.getAlternativeVersionId() };
  docs[path] = d;
  order.push(path);
  model.onDidChangeContent(function () { renderTabs(); });
  activate(path);
}
function newFile() {
  var path = fs.newPath();
  if (!path) return;
  if (docs[path]) { activate(path); return; }
  var model = monaco.editor.createModel('', langFor(path), monaco.Uri.file(path));
  docs[path] = { path: path, model: model, viewState: null, savedVersion: -1 };
  order.push(path);
  model.onDidChangeContent(function () { renderTabs(); });
  activate(path);
}
function activate(path) {
  if (active && docs[active]) docs[active].viewState = editor.saveViewState();
  active = path;
  var d = docs[path];
  $('editor-area').className = '';
  editor.setModel(d.model);
  if (d.viewState) editor.restoreViewState(d.viewState);
  editor.focus();
  document.title = basename(path) + (isDirty(d) ? ' ●' : '') + ' - Visual Studio Code';
  $('title').textContent = document.title;
  $('st-lang').textContent = langLabel(d.model.getLanguageId());
  selected = path;
  renderTabs();
  renderTree();
  updatePos();
}
function closeFile(path) {
  var d = docs[path];
  if (!d) return;
  if (isDirty(d) && !window.confirm('Discard changes to ' + basename(path) + '?')) return;
  d.model.dispose();
  delete docs[path];
  order.splice(order.indexOf(path), 1);
  if (active === path) {
    active = null;
    if (order.length) activate(order[order.length - 1]);
    else {
      editor.setModel(null);
      $('editor-area').className = 'empty';
      document.title = 'Visual Studio Code';
      $('title').textContent = document.title;
      renderTabs();
      renderTree();
    }
  } else renderTabs();
}
function save(as) {
  if (!active) return;
  var d = docs[active];
  var path = d.path;
  if (as || d.savedVersion === -1) {
    var p = fs.dialog('save');
    if (!p) return;
    if (p !== path) {
      /* Re-key the document under its new name. */
      var text = d.model.getValue();
      d.model.dispose();
      delete docs[path];
      order.splice(order.indexOf(path), 1);
      active = null;
      var model = monaco.editor.createModel(text, langFor(p), monaco.Uri.file(p));
      d = { path: p, model: model, viewState: null, savedVersion: -1 };
      docs[p] = d;
      order.push(p);
      model.onDidChangeContent(function () { renderTabs(); });
      active = p;
      editor.setModel(model);
      path = p;
    }
  }
  var ok = false;
  try { ok = fs.write(path, d.model.getValue()); } catch (e) { showError('write ' + path + ': ' + e); }
  if (ok) {
    d.savedVersion = d.model.getAlternativeVersionId();
    status('Saved ' + path);
    refresh();
  } else status('Could not write ' + path);
  renderTabs();
  document.title = basename(path) + ' - Visual Studio Code';
  $('title').textContent = document.title;
}

/* Every keystroke lands here; rebuild only when what the strip shows
 * changed -- a rebuilt strip is a re-box and a repaint per character. */
var tabsSig = null;
function renderTabs() {
  var sig = active + '|' + order.map(function (p) {
    return p + (isDirty(docs[p]) ? '*' : '');
  }).join('|');
  if (sig === tabsSig) return;
  tabsSig = sig;
  var tabs = $('tabs');
  tabs.textContent = '';
  for (var i = 0; i < order.length; i++) {
    (function (path) {
      var d = docs[path], dirty = isDirty(d);
      var t = document.createElement('div');
      t.className = 'tab' + (path === active ? ' active' : '') + (dirty ? ' dirty' : '');
      t.title = path;
      var ico = document.createElement('span'); ico.className = 'tico'; ico.textContent = iconFor(basename(path), false);
      var nm = document.createElement('span'); nm.textContent = basename(path);
      var x = document.createElement('span'); x.className = 'tclose'; x.textContent = dirty ? '●' : '×';
      x.onclick = function (e) { e.stopPropagation(); closeFile(path); };
      t.appendChild(ico); t.appendChild(nm); t.appendChild(x);
      t.onclick = function () { activate(path); };
      tabs.appendChild(t);
    })(order[i]);
  }
  if (active && docs[active]) {
    var title = basename(active) + (isDirty(docs[active]) ? ' ●' : '') + ' - Visual Studio Code';
    if (document.title !== title) { document.title = title; $('title').textContent = title; }
  }
}
function updatePos() {
  if (!editor || !active) return;
  var p = editor.getPosition();
  if (!p) return;
  var sel = editor.getSelection();
  var n = sel && !sel.isEmpty() ? docs[active].model.getValueLengthInRange(sel) : 0;
  var txt = 'Ln ' + p.lineNumber + ', Col ' + p.column + (n ? ' (' + n + ' selected)' : '');
  var el = $('st-pos');
  if (el.textContent !== txt) el.textContent = txt;
}
var statusTimer = null;
function status(msg) {
  $('st-msg').textContent = msg;
  if (statusTimer) clearTimeout(statusTimer);
  statusTimer = setTimeout(function () { $('st-msg').textContent = ''; }, 4000);
}

function layout() {
  if (!editor) return;
  var el = $('editor');
  editor.layout({ width: el.clientWidth, height: el.clientHeight });
}
function toggleSidebar() {
  var sb = $('sidebar');
  sb.className = sb.className ? '' : 'hidden';
  $('act-explorer').className = 'act' + (sb.className ? '' : ' active');
  layout();
}

/* ------------------------------------------------------------------ boot */
function boot() {
  monaco = window.monaco;
  splash('Creating editor…');
  indexLanguages();

  editor = monaco.editor.create($('editor'), {
    theme: 'vs-dark',
    fontFamily: 'Consolas, "DejaVu Sans Mono", monospace',
    fontSize: 14,
    lineHeight: 20,
    automaticLayout: false,
    minimap: { enabled: false },
    scrollBeyondLastLine: false,
    renderWhitespace: 'none',
    smoothScrolling: false,
    cursorBlinking: 'solid',
    mouseWheelZoom: false,
    tabSize: 4,
    wordWrap: 'off',
    /* No web workers here: everything Monaco computes in a worker runs on
     * the main thread after every edit. Drop what costs per keystroke and
     * is barely seen. */
    stickyScroll: { enabled: false },
    occurrencesHighlight: 'off',
    selectionHighlight: false,
    links: false,
    colorDecorators: false,
    codeLens: false,
    lightbulb: { enabled: 'off' },
    unicodeHighlight: { ambiguousCharacters: false, invisibleCharacters: false, nonBasicASCII: false },
    wordBasedSuggestions: 'currentDocument',
    hover: { delay: 800 }
  });
  editor.setModel(null);
  $('editor-area').className = 'empty';

  var KM = monaco.KeyMod, KC = monaco.KeyCode;
  editor.addCommand(KM.CtrlCmd | KC.KeyS, function () { save(false); });
  editor.addCommand(KM.CtrlCmd | KM.Shift | KC.KeyS, function () { save(true); });
  editor.addCommand(KM.CtrlCmd | KC.KeyB, toggleSidebar);
  editor.addCommand(KM.CtrlCmd | KC.KeyN, newFile);
  editor.onDidChangeCursorPosition(updatePos);
  editor.onDidChangeCursorSelection(updatePos);

  document.addEventListener('keydown', function (e) {
    if (!e.ctrlKey || e.altKey) return;
    var k = (e.key || '').toLowerCase();
    if (k === 's') { e.preventDefault(); save(e.shiftKey); }
    else if (k === 'b') { e.preventDefault(); toggleSidebar(); }
  });

  $('btn-new').onclick = newFile;
  $('w-new').onclick = function (e) { e.preventDefault(); newFile(); };
  $('btn-refresh').onclick = refresh;
  $('btn-open').onclick = $('w-open').onclick = function (e) {
    if (e) e.preventDefault();
    var p = fs.dialog('dir');
    if (p) setRoot(p);
  };
  $('path-input').onkeydown = function (e) {
    if (e.key === 'Enter' || e.keyCode === 13) setRoot(this.value.trim());
  };
  $('act-explorer').onclick = toggleSidebar;
  $('act-search').onclick = function () { if (active) { editor.focus(); editor.getAction('actions.find').run(); } };
  $('act-palette').onclick = function () { if (active) { editor.focus(); editor.trigger('act', 'editor.action.quickCommand', null); } };
  $('act-about').onclick = function () {
    window.alert('Visual Studio Code on ColibriOS\n\nMonaco editor ' + (monaco.version || '0.52.2') +
      ' in NetSurf.\nFiles: ' + fs.name + '\n' + navigator.userAgent);
  };
  window.addEventListener('resize', layout);

  $('st-backend').textContent = '⚡ ' + (fs instanceof NativeFS ? 'ColibriOS' : 'Web');
  $('w-backend').textContent = 'Files: ' + fs.name + '. Workspace: ' + root;

  renderTree();
  $('shell').hidden = false;
  $('splash').hidden = true;
  layout();

  /* Open the first file so the editor is on screen at once. */
  var list = entries[root];
  if (list) for (var i = 0; i < list.length; i++) {
    if (!list[i].dir && /\.(c|js|md|txt)$/i.test(list[i].name)) { openFile(join(root, list[i].name)); break; }
  }
}

/* Monaco: AMD loader, threaded workers (see the header comment). */
window.MonacoEnvironment = {
  getWorker: function (id, label) {
    if (typeof window.__nsWorkerSpawn !== 'function' && navigator.userAgent.indexOf('KolibriOS') >= 0)
      throw new Error('no threaded workers: main-thread fallback');
    return new Worker(new URL('vs/base/worker/workerMain.js', location.href).href + '#' + label, { name: label });
  }
};
window.require.config({ paths: { vs: 'vs' } });
splash('Loading vs/editor/editor.main.js (3.7 MB)…');
var t0 = Date.now();
window.require(['vs/editor/editor.main'], function () {
  splash('Monaco loaded in ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
  try { boot(); } catch (e) { showError('boot: ' + (e && e.stack || e)); splash('Editor failed to start: ' + e); }
}, function (err) {
  showError('loader: ' + (err && (err.message || err.errorCode) || err));
  splash('Could not load Monaco: ' + (err && (err.message || err.errorCode) || err));
});

})();

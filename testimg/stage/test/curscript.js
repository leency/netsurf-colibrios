/* External classic script for curscript.html: records what
 * document.currentScript looked like while it was running. */
window.curscriptExternal = {
  node: document.currentScript,
  tag: document.currentScript ? document.currentScript.tagName : null,
  src: document.currentScript ? document.currentScript.getAttribute('src') : null,
  id: document.currentScript ? document.currentScript.id : null
};

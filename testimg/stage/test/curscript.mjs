/* Module script for curscript.html.  A module runs with no current script,
 * so this must record null. */
window.curscriptModule = {
  value: document.currentScript,
  isNull: document.currentScript === null
};

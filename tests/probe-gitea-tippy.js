/* F4 probe: gitea clone dropdown positioned ~300px too far right.
 *
 * The popup (#tippy-1) is position:absolute; right:0; transform:
 * translate(-27px, 232px).  Working back through popper's mapToStyles
 *   x = desiredLeft + popperWidth - offsetParent.clientWidth
 * with our containing block 997 wide gives desiredLeft = 703, and for
 * placement "bottom-end" desiredLeft = reference.right - popperWidth, so
 * popper saw the Code button's right edge at ~970.  The button actually sits
 * at 574..670 -- which is where it lands once the sidebar grid has been laid
 * out.  At 965 (full width, no sidebar) its right edge would be ~966.
 *
 * So the question is WHICH layout popper measured against.  Run this with the
 * dropdown OPEN.
 */
(function () {
  function log(s) { console.log('PROBE ' + s); }
  function safe(f, d) {
    try { return f(); }
    catch (e) { return (d || '?') + ':' + e; }
  }
  function r(el) {
    return safe(function () {
      if (!el) return 'null';
      var b = el.getBoundingClientRect();
      return 'l=' + b.left + ' t=' + b.top + ' w=' + b.width +
             ' h=' + b.height + ' r=' + b.right;
    }, 'rect');
  }
  function desc(el) {
    return safe(function () {
      if (!el) return 'null';
      return el.nodeName + '#' + (el.id || '-') +
             '.[' + String(el.className || '').slice(0, 40) + ']';
    }, 'desc');
  }

  log('==== begin ====');

  var btn = document.querySelector('.js-btn-clone-panel');
  var pop = document.querySelector('#tippy-1') ||
            document.querySelector('.tippy-box');
  if (pop && pop.className && pop.className.indexOf('tippy-box') >= 0 &&
      pop.parentNode) {
    pop = pop.parentNode;           /* want the positioned container */
  }

  log('btn  ' + desc(btn) + ' ' + r(btn));
  log('pop  ' + desc(pop) + ' ' + r(pop));

  /* What popper's mapToStyles reads. */
  log('pop.offsetParent = ' + desc(pop && pop.offsetParent));
  log('pop.offsetParent.clientWidth = ' +
      safe(function () { return pop.offsetParent.clientWidth; }, 'cw'));
  log('documentElement.clientWidth = ' + document.documentElement.clientWidth +
      ' body.clientWidth = ' + safe(function () {
        return document.body.clientWidth; }, 'bw'));
  log('pop.style = [' + safe(function () {
        return (pop.getAttribute('style') || '').slice(0, 200); }, 'st') + ']');

  /* The column the button lives in: 669 when the sidebar is laid out,
   * 965 when it is not.  If popper measured mid-layout this is the value
   * that was different. */
  log('filelist ' + r(document.querySelector('.repo-home-filelist')));
  log('grid     ' + r(document.querySelector('.repo-grid-filelist-sidebar')));
  log('btnrow   ' + r(document.querySelector('.repo-button-row-right')));

  /* Decisive: ask popper to recompute NOW, against the settled layout.
   * If the popup jumps into place, nothing is wrong with our geometry
   * getters -- popper simply measured too early. */
  var inst = safe(function () { return btn._tippy; }, null);
  log('tippy instance = ' + (inst ? 'yes' : 'no'));
  if (inst && inst.popperInstance) {
    safe(function () {
      inst.popperInstance.update();
      return 1;
    }, 'update');
    log('after update pop ' + r(pop));
    log('after update style [' + safe(function () {
          return (pop.getAttribute('style') || '').slice(0, 200); }, 'st') + ']');
  }

  log('==== end ====');
})();

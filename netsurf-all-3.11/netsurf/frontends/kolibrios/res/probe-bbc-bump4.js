/* F4 probe: bbc.com article video -- "play" does nothing.
 *
 * The log says the click lands on the right box and the DOM re-boxes, but
 * nothing is ever fetched: no emp.bbci.co.uk request after bump-4.js, no
 * mediaselector, no .mp4/.m3u8. The one jserror ("onReady timeout expired
 * after 30000 ms") is Optimizely's A/B SDK, not the player.
 *
 * bump-4.js registers itself ONLY as an AMD module:
 *     "function"==typeof define && define.amd && define("bump-4",[],...)
 * and our log shows it executed BEFORE require.js (both are <script async
 * defer>, and require.js lost the race: tls=1000ms). So `define` did not
 * exist when bump-4 ran and the module may never have registered -- in
 * which case whatever the play button does with require(['bump-4']) never
 * resolves. This asks the live page which half is true.
 */
(function () {
  function log(s) { console.log('PROBE ' + s); }
  function safe(f, d) {
    try { return f(); }
    catch (e) { return d + ':' + e; }
  }
  function has(v) { return typeof v; }

  log('--- bbc player state ---');
  log('define=' + has(window.define) +
      ' define.amd=' + safe(function () { return !!(window.define && window.define.amd); }, 'ERR') +
      ' require=' + has(window.require) +
      ' requirejs=' + has(window.requirejs));
  log('embeddedMedia=' + has(window.embeddedMedia) +
      ' version=' + safe(function () { return window.embeddedMedia.version; }, 'ERR') +
      ' api=' + safe(function () { return has(window.embeddedMedia.api.player); }, 'ERR'));

  /* requirejs internals: is bump-4 defined, or stuck in the registry? */
  safe(function () {
    var ctx = window.requirejs.s.contexts._;
    log('rjs defined=[' + Object.keys(ctx.defined).slice(0, 40).join(',') + ']');
    log('rjs registry(pending)=[' + Object.keys(ctx.registry).slice(0, 40).join(',') + ']');
    log('rjs urlFetched=[' + Object.keys(ctx.urlFetched || {}).join(' | ').slice(0, 400) + ']');
    log('rjs paths bump-4=' + safe(function () { return ctx.config.paths['bump-4']; }, 'ERR'));
    return 1;
  }, 'rjs');

  /* the player placeholder in the article */
  safe(function () {
    var sel = ['[data-e2e="media-player"]', '.smp', '[id^=bbcMediaPlayer]',
               '[data-testid*=media]', 'div[class*=MediaPlayer]',
               'div[class*=StyledPlayer]', '[data-bbc-container]'];
    for (var i = 0; i < sel.length; i++) {
      var n = document.querySelectorAll(sel[i]);
      if (n.length) {
        log('placeholder ' + sel[i] + ' n=' + n.length +
            ' id=' + n[0].id + ' cls=' + String(n[0].className).slice(0, 120) +
            ' html=' + String(n[0].innerHTML).slice(0, 200));
      }
    }
    log('video els=' + document.getElementsByTagName('video').length +
        ' iframes=' + document.getElementsByTagName('iframe').length);
    var v = document.getElementsByTagName('video')[0];
    if (v) {
      log('video src=[' + v.currentSrc + '] readyState=' + v.readyState +
          ' paused=' + v.paused + ' err=' + (v.error && v.error.code));
    }
    var f = document.getElementsByTagName('iframe');
    for (var k = 0; k < f.length && k < 8; k++) {
      log('iframe[' + k + '] src=' + String(f[k].src).slice(0, 160));
    }
    return 1;
  }, 'dom');

  /* Force the module the site's play handler is waiting for, and see whether
   * requirejs can even fetch it now. */
  safe(function () {
    if (!window.requirejs) { log('no requirejs, skipping force'); return 1; }
    log('forcing require([bump-4])');
    window.requirejs(['bump-4'], function (m) {
      log('bump-4 RESOLVED api=' + has(m && m.player));
    }, function (e) {
      log('bump-4 FAILED ' + e + ' modules=' + (e && e.requireModules));
    });
    return 1;
  }, 'force');

  log('--- end ---');
})();

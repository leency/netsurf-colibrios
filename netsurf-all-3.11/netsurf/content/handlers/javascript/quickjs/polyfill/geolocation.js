/* navigator.geolocation.
 *
 * The port cannot locate the device, so every request is refused -- but it
 * has to be refused the way a browser does, through the error callback,
 * not by not existing. olx.ua asks for a position the moment its location
 * field is focused; with `geolocation` undefined that read threw inside a
 * React render, and React answered by unmounting the subtree, so clicking
 * the field made the entire search bar disappear.
 *
 * PERMISSION_DENIED is the code to report: it is what a user who clicks
 * "Block" produces, so every site has a path for it (fall back to the
 * manual region picker) -- whereas POSITION_UNAVAILABLE invites retries.
 *
 * The objects are Firefox's interfaces, not a bag of functions:
 * Geolocation, GeolocationPosition, GeolocationCoordinates and
 * GeolocationPositionError all exist as names (bot checks list them;
 * BotGuard reads GeolocationPosition off window), the error is an instance
 * of the last with its constants, and the methods live on
 * Geolocation.prototype. No position is ever produced, so the two position
 * interfaces never get an instance. */
(function (global, nsk) {
  "use strict";
  var def = nsk.def, nsIllegalInterface = nsk.nsIllegalInterface,
      nsNavAccessor = nsk.nsNavAccessor, nsProtoConst = nsk.nsProtoConst,
      nsProtoGetter = nsk.nsProtoGetter, nsProtoMethod = nsk.nsProtoMethod,
      nsSlot = nsk.nsSlot;

  var nav = global.navigator;
  var SLOT = '\x01\x01NSK_geo';
  var ERR = '\x01\x01NSK_geoError';
  var Geolocation, Position, Coordinates, PositionError, geo;
  var watchId = 0;

  if (!nav) {
    return;
  }

  Geolocation = nsIllegalInterface('Geolocation');
  Position = nsIllegalInterface('GeolocationPosition');
  Coordinates = nsIllegalInterface('GeolocationCoordinates');
  PositionError = nsIllegalInterface('GeolocationPositionError');

  ['coords', 'timestamp'].forEach(function (n) {
    nsProtoGetter(Position.prototype, n, function () {
      return nsSlot(this, SLOT, 'get ' + n, 'GeolocationPosition')[n];
    });
  });
  ['accuracy', 'altitude', 'altitudeAccuracy', 'heading', 'latitude',
   'longitude', 'speed'].forEach(function (n) {
    nsProtoGetter(Coordinates.prototype, n, function () {
      return nsSlot(this, SLOT, 'get ' + n, 'GeolocationCoordinates')[n];
    });
  });

  nsProtoConst(PositionError, 'PERMISSION_DENIED', 1);
  nsProtoConst(PositionError, 'POSITION_UNAVAILABLE', 2);
  nsProtoConst(PositionError, 'TIMEOUT', 3);
  ['code', 'message'].forEach(function (n) {
    nsProtoGetter(PositionError.prototype, n, function () {
      return nsSlot(this, ERR, 'get ' + n, 'GeolocationPositionError')[n];
    });
  });

  function deny(error) {
    var err;

    if (typeof error !== 'function') {
      return;
    }
    err = Object.create(PositionError.prototype);
    try {
      Object.defineProperty(err, ERR, {
        value: { code: 1, message: 'User denied geolocation prompt' }
      });
    } catch (e0) { }
    /* Asynchronously: the spec never calls back synchronously, and a
     * caller that sets state in the error path would otherwise do it
     * mid-render. */
    setTimeout(function () {
      try {
        error(err);
      } catch (e) { }
    }, 0);
  }

  /* The success callback is required, as the IDL makes it. */
  function callable(fn, method) {
    if (typeof fn !== 'function') {
      throw new TypeError('Geolocation.' + method +
                          ': Argument 1 is not callable.');
    }
  }

  nsProtoMethod(Geolocation.prototype, 'getCurrentPosition',
                function (success, error) {
    callable(success, 'getCurrentPosition');
    deny(error);
  }, 1);
  nsProtoMethod(Geolocation.prototype, 'watchPosition',
                function (success, error) {
    callable(success, 'watchPosition');
    deny(error);
    return ++watchId;
  }, 1);
  nsProtoMethod(Geolocation.prototype, 'clearWatch', function (id) { }, 1);

  geo = Object.create(Geolocation.prototype);
  try {
    Object.defineProperty(geo, SLOT, { value: {} });
  } catch (e) { }
  nsNavAccessor(nav, 'geolocation', geo);

  def('Geolocation', Geolocation);
  def('GeolocationPosition', Position);
  def('GeolocationCoordinates', Coordinates);
  def('GeolocationPositionError', PositionError);
})

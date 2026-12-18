/*
 * Generics for the QuickJS bindings in NetSurf
 *
 * The result of this *MUST* be setting a NetSurf object only.
 *
 * That object will then be absorbed into the global object as a hidden
 * object which is used by the rest of the bindings.
 */

/* The helpers below must not become globals of their own: page scripts see
 * this global object, and only the NetSurf name is taken back out of it.
 */
var NetSurf = (function() {


/* ---- Custom elements ---------------------------------------------------
 *
 * https://html.spec.whatwg.org/multipage/custom-elements.html
 *
 * The registry, the definitions and the reactions live here rather than in
 * the binding layer because the trick every custom element constructor rests
 * on -- `super()` handing back the element the browser is upgrading -- needs
 * new.target, and C has no way to see it. The binding installs the interface
 * objects (ceInstall) and calls the ceCreated/ceConnected/ceDisconnected/
 * ceAttributeChanged hooks as libdom reports the corresponding mutations.
 *
 * Deviations from the spec, deliberate and worth knowing about:
 *  - reactions run synchronously at the point the DOM reports the change,
 *    rather than being queued on the custom element reaction stack and
 *    drained via the backup element queue. Ordering is observably different
 *    only for a script that mutates the DOM from inside a reaction.
 *  - adoptedCallback is never invoked: nothing here moves nodes between
 *    documents.
 *  - upgrades ARE shadow-inclusive (ceCandidates walks every
 *    `<template shadowrootmode>` content fragment), but a shadow root is
 *    reached through the document rather than through a registry, so a root
 *    detached from the document at the moment of define() is not searched.
 */

var ceDefsByName = new Map();	/* name -> definition */
var ceDefsByCtor = new Map();	/* constructor -> definition */
var ceWhenDefined = new Map();	/* name -> {promise, resolve} */
var ceStack = [];		/* the custom element construction stack */
var ceSuppress = 0;		/* >0: createElement must not upgrade */
var ceNotify = null;		/* tells the binding what to report, per define */
/* Symbol.for(), not Symbol(): generics.js runs once per REALM, and
 * same-origin frames share this heap -- so a per-realm Symbol would be a
 * different key in each of them, while the elements and the prototypes they
 * hang off are shared. Element.prototype.attachInternals is the case that
 * exposed it: whichever realm ran ceInstall last owns that method, and it
 * looked for ITS symbol on an element the main document had upgraded under
 * another. redhat.com's rh-icon then failed with "attachInternals() called on
 * a non-custom element" -- the same 138 dead components, one layer down. The
 * registry is per-realm; the state written onto a NODE must not be. */
var ceStateKey = (typeof Symbol == 'function' && Symbol.for) ?
	Symbol.for('netsurf.customElementState') :
	'__ns_custom_element_state';

/* Names the spec reserves for SVG/MathML elements that already contain a
 * hyphen. */
var ceReserved = [
    'annotation-xml', 'color-profile', 'font-face', 'font-face-src',
    'font-face-uri', 'font-face-format', 'font-face-name', 'missing-glyph'
];

/* PotentialCustomElementName, minus the extended unicode ranges the
 * production allows: a name starts with an ASCII lowercase letter, contains
 * a hyphen, and has no uppercase in it. */
var ceValidName = function(name) {
    if (typeof name != 'string' || name.indexOf('-') < 1) {
	return false;
    }
    if (ceReserved.indexOf(name) !== -1) {
	return false;
    }
    return /^[a-z][-._0-9a-z]*$/.test(name);
};

/* A real DOMException once polyfill.js has made one: GitHub's register()
 * swallows a repeat define() only if `e instanceof DOMException`, and threw
 * the plain Error on (toggle-switch). Before that, an Error with the name. */
var ceError = function(name, message) {
    if (typeof DOMException === 'function') {
	return new DOMException(message, name);
    }
    var e = new Error(message);
    e.name = name;
    return e;
};

var ceReport = function(what, e) {
    try {
	/* The stack matters more here than anywhere else: the message alone
	 * ("TypeError: not a function") says nothing about WHICH call in a
	 * minified constructor failed. */
	console.error('custom element ' + what + ': ' + e +
		      ((e && e.stack) ? '\n' + e.stack : ''));
    } catch (ignored) {
    }
};

/* An element is connected when the document is its SHADOW-INCLUDING root.
 *
 * Node.isConnected answers exactly that, and answers it in C: it hops from a
 * shadow root's content fragment to the <template> holding it, which is the
 * step a parentNode walk cannot take -- a fragment has no parent, so the
 * walk below dead-ends inside every shadow tree and reports false.
 *
 * That mattered as soon as define() started finding candidates inside shadow
 * roots (see ceCandidates): an element upgraded there would run its
 * constructor and then be told it is not in the document, so ceUpgrade()
 * skipped its connectedCallback -- which for a Lit component is the call
 * that creates the render root and releases the first update. Upgraded and
 * permanently un-rendered is worse than not upgraded at all.
 *
 * The walk stays as the fallback for a binding without the getter, and
 * Node.contains() is not among these bindings. */
var ceIsConnected = function(el) {
    var doc = globalThis.document;
    var n;

    if (el !== null && el !== undefined &&
	typeof el.isConnected == 'boolean') {
	return el.isConnected;
    }

    for (n = el; n !== null && n !== undefined; n = n.parentNode) {
	if (n === doc) {
	    return true;
	}
    }
    return false;
};

/* Collect el and every element beneath it, in tree order, into out.
 *
 * Walks firstElementChild/nextElementSibling rather than indexing
 * getElementsByTagName('*'): that collection is live, and libdom re-walks
 * the tree from the root for every .length and every [i], so an indexed
 * loop over it is O(n^2) in the size of the subtree. seznam.cz's login
 * widget defines 11 custom elements over a ~4000-element document and
 * spent 18 s of its 21 s startup in exactly that loop. The sibling
 * getters cost O(local), which makes this walk O(n). */
var ceCollect = function(el, out) {
    var c = el.firstElementChild;
    var kids, i;

    out.push(el);
    if (c === undefined) {
	/* Traversal getters not bound: fall back to the live collection. */
	if (typeof el.getElementsByTagName == 'function') {
	    kids = el.getElementsByTagName('*');
	    for (i = 0; kids !== null && i < kids.length; i++) {
		out.push(kids[i]);
	    }
	}
	return;
    }
    for (; c !== null; c = c.nextElementSibling) {
	ceCollect(c, out);
    }
};

/** How many shadow roots one scan will collect before it gives up. */
var CE_SHADOW_ROOT_MAX = 4096;

/* What marks a <template> as a shadow root. `shadowrootmode` is the standard
 * attribute and the one Element.attachShadow() writes; `shadowroot` was the
 * name the original Chrome prototype used and is still emitted by real sites
 * (www.redhat.com sends both). html/shadow.c accepts either, so this must
 * too, or a page using only the old spelling gets its roots searched by the
 * renderer and skipped here. */
var CE_SHADOW_SEL = 'template[shadowrootmode],template[shadowroot]';

/* Every shadow root in the document, as the content fragments that hold them.
 *
 * A shadow root in this engine IS a `<template shadowrootmode>` element --
 * whether the parser built it (declarative) or Element.attachShadow() did
 * (polyfill.js) -- and its children live in that template's content
 * DocumentFragment. A fragment implements ParentNode, so it takes the same
 * querySelectorAll the document does, which keeps the search in libdom
 * rather than crossing the bridge per element.
 *
 * Shadow trees nest freely -- a design system puts a component inside a
 * component's template -- and a nested root's template is inside the outer
 * root's fragment, where the document-level query cannot see it. So the
 * fragments are worked through as a queue, each one asked for the roots
 * nested inside it.
 *
 * The bare <template> is never handed back: only its content fragment. A
 * template element's own child list is always empty, so querying the element
 * would silently answer "nothing here" for every root on the page.
 */
var ceShadowRoots = function(doc) {
    var out = [], queue = [], list, frag, i, seen = 0;

    if (typeof doc.querySelectorAll != 'function') {
	return out;
    }
    try {
	list = doc.querySelectorAll(CE_SHADOW_SEL);
    } catch (e) {
	return out;
    }
    if (list === null || list === undefined) {
	return out;
    }
    for (i = 0; i < list.length; i++) {
	queue.push(list[i]);
    }

    while (seen < queue.length && seen < CE_SHADOW_ROOT_MAX) {
	var tmpl = queue[seen++];

	frag = null;
	try {
	    frag = tmpl.content;
	} catch (e2) {
	    frag = null;
	}
	if (frag === null || frag === undefined ||
	    typeof frag.querySelectorAll != 'function') {
	    continue;
	}
	out.push(frag);

	try {
	    list = frag.querySelectorAll(CE_SHADOW_SEL);
	} catch (e3) {
	    list = null;
	}
	if (list === null || list === undefined) {
	    continue;
	}
	for (i = 0; i < list.length; i++) {
	    queue.push(list[i]);
	}
    }

    return out;
};

/* The elements a definition could upgrade, as a plain array.
 *
 * customElements.define() used to walk the whole document from JS for every
 * definition. The walk itself is O(n), but each element costs three crossings
 * into the binding, and a page that defines hundreds of elements pays that
 * over the whole document hundreds of times. querySelectorAll does the same
 * filtering inside libdom in one pass and hands back only the matches, which
 * is a couple of crossings per definition rather than three per element.
 *
 * `isName` is the definition's name when it is a customized built-in
 * (`{extends: 'button'}`), where the element to look for is the built-in
 * carrying `is="name"`. Both forms are safe to splice into a selector:
 * ceValidName() has already rejected anything that is not a lowercase name
 * starting with a letter and containing a dash, and a built-in's localName
 * comes from the same alphabet.
 */
var ceCandidates = function(doc, localName, isName) {
    var out = [], list, i, roots, r;

    if (typeof doc.querySelectorAll == 'function') {
	try {
	    list = doc.querySelectorAll(isName !== null ?
		    (localName + '[is="' + isName + '"]') : localName);
	} catch (e) {
	    list = null;
	}
	if (list !== null && list !== undefined) {
	    for (i = 0; i < list.length; i++) {
		out.push(list[i]);
	    }

	    /* ...and the same query inside every shadow root, which
	     * document.querySelectorAll does not enter.
	     *
	     * A component stamped into a shadow root BEFORE its own module
	     * arrives is the ordinary shape of a code-split app: archive.org's
	     * <app-root> renders <psa-banners>, <app-footer>, <modal-manager>
	     * and <ia-dropdown-search-bar> into its shadow root, and each of
	     * those is defined later by its own dynamic import(). Searching
	     * only the light DOM meant define() found none of them, so they
	     * stayed plain HTMLElements for the life of the page -- four of
	     * the six components on the home page, with nothing logged.
	     *
	     * Cost when a page has no shadow DOM at all -- which is nearly
	     * all of them -- is one extra selector query per define() that
	     * matches nothing. */
	    roots = ceShadowRoots(doc);
	    for (r = 0; r < roots.length; r++) {
		try {
		    list = roots[r].querySelectorAll(isName !== null ?
			    (localName + '[is="' + isName + '"]') : localName);
		} catch (e2) {
		    list = null;
		}
		if (list === null || list === undefined) {
		    continue;
		}
		for (i = 0; i < list.length; i++) {
		    out.push(list[i]);
		}
	    }
	    return out;
	}
    }

    /* No selector engine: the old full-document walk, filtered here. */
    if (doc.documentElement) {
	var all = [], keep = [];
	ceCollect(doc.documentElement, all);
	for (i = 0; i < all.length; i++) {
	    if (ceLocalName(all[i]) === localName) {
		keep.push(all[i]);
	    }
	}
	return keep;
    }
    return out;
};

/* el and every element beneath it, in tree order. */
var ceTree = function(el) {
    var out = [];
    ceCollect(el, out);
    return out;
};

/* Element.localName is not bound; tagName is, and is uppercase for HTML. */
var ceLocalName = function(el) {
    var n = el.localName;
    if (typeof n != 'string') {
	n = el.tagName;
    }
    return (typeof n == 'string') ? n.toLowerCase() : '';
};

/* The definition el is an instance of, autonomous or customized built-in
 * (`is`), or null when the element is not a custom element. */
var ceDefinitionFor = function(el) {
    var local = ceLocalName(el);
    var is = null;
    var def;
    if (local === '') {
	return null;
    }
    if (typeof el.getAttribute == 'function') {
	is = el.getAttribute('is');
    }
    def = ceDefsByName.get((is !== null && is !== '') ? is : local);
    if (def === undefined) {
	return null;
    }
    /* `is` on the wrong element, or a definition that extends something
     * else, is not a match. */
    return (def.localName === local) ? def : null;
};

/* A reaction must not take the page down with it. */
var ceInvoke = function(el, fn, args, what) {
    try {
	fn.apply(el, args);
    } catch (e) {
	ceReport(what, e);
    }
};

var ceAttrReactions = function(el, st) {
    var def = st.def;
    var i, name;
    if (def.callbacks.attributeChanged === undefined) {
	return;
    }
    for (i = 0; i < def.observed.length; i++) {
	name = def.observed[i];
	if (el.hasAttribute(name)) {
	    ceInvoke(el, def.callbacks.attributeChanged,
		     [name, null, el.getAttribute(name), null],
		     def.name + '.attributeChangedCallback');
	}
    }
};

/* A form-associated element learns which <form> it belongs to as it enters
 * and leaves the tree. The spec re-runs this on every move that changes the
 * owner; here the two ends of a move are a disconnect and a connect, which
 * produce the same pair of calls. */
var ceFormAssociateReaction = function(el, st, form) {
    if (st.def.formAssociated !== true) {
	return;
    }
    if (st.formOwner === form) {
	return;
    }
    st.formOwner = form;
    if (st.def.callbacks.formAssociated !== undefined) {
	ceInvoke(el, st.def.callbacks.formAssociated, [form],
		 st.def.name + '.formAssociatedCallback');
    }
};

var ceConnectReaction = function(el, st) {
    if (st.connected) {
	return;
    }
    st.connected = true;
    if (st.def.callbacks.connected !== undefined) {
	ceInvoke(el, st.def.callbacks.connected, [],
		 st.def.name + '.connectedCallback');
    }
    ceFormAssociateReaction(el, st, eiFormOwner(el));
};

var ceDisconnectReaction = function(el, st) {
    if (!st.connected) {
	return;
    }
    st.connected = false;
    if (st.def.callbacks.disconnected !== undefined) {
	ceInvoke(el, st.def.callbacks.disconnected, [],
		 st.def.name + '.disconnectedCallback');
    }
    ceFormAssociateReaction(el, st, null);
};

/* Try to upgrade one element. An element which has already been upgraded, has
 * failed to upgrade, or is mid-upgrade carries state and is left alone.
 * `connecting` says the caller knows the element has just become connected,
 * which saves walking to the document to find out. */
var ceUpgrade = function(el, connecting) {
    var st = el[ceStateKey];
    var def, slot, out;

    if (st !== undefined && st !== null) {
	return;
    }
    def = ceDefinitionFor(el);
    if (def === null) {
	return;
    }

    st = { def: def, state: 'upgrading', connected: false };
    el[ceStateKey] = st;

    slot = { element: el, def: def, taken: false };
    ceStack.push(slot);
    try {
	out = Reflect.construct(def.ctor, [], def.ctor);
	if (out !== el) {
	    throw new TypeError(
		'constructor did not return the element being upgraded');
	}
	st.state = 'custom';
    } catch (e) {
	st.state = 'failed';
	ceReport(def.name, e);
	return;
    } finally {
	ceStack.pop();
    }

    /* Reactions the upgrade enqueued, in spec order: the observed attributes
     * the element already carries, then connectedCallback. */
    ceAttrReactions(el, st);
    if (connecting === true || ceIsConnected(el)) {
	ceConnectReaction(el, st);
    }
};

/* The body of every interface object: what `super()` reaches, and what
 * `new SomeElement()` reaches for an interface a page may not construct.
 *
 * During an upgrade the element being upgraded is on the construction stack
 * and is handed back, so it becomes `this` in the derived constructor. Off
 * the stack, only a registered custom element constructor may build anything:
 * everything else is an illegal constructor, as the spec says.
 */
var ceConstruct = function(newTarget, iface, args) {
    var slot = (ceStack.length > 0) ? ceStack[ceStack.length - 1] : null;
    var def, el, made;

    if (typeof newTarget != 'function') {
	/* called without new */
	throw new TypeError('Illegal constructor');
    }

    /* The construction stack is per-definition in the spec; here it is one
     * stack, so the slot must be checked against the constructor actually
     * running -- `new XOther()` from inside an upgrade must not be handed
     * the element XFoo is being upgraded to. During an upgrade new.target
     * is the registered constructor, so matching definitions is enough. */
    if (slot !== null && slot.taken === false &&
	ceDefsByCtor.get(newTarget) !== slot.def) {
	slot = null;
    }

    if (slot !== null && slot.taken === false) {
	slot.taken = true;
	el = slot.element;
	if (typeof newTarget.prototype == 'object' &&
	    newTarget.prototype !== null) {
	    Object.setPrototypeOf(el, newTarget.prototype);
	}
	return el;
    }

    def = ceDefsByCtor.get(newTarget);
    if (def === undefined) {
	made = (iface !== undefined &&
		Object.prototype.hasOwnProperty.call(ceNativeCtors, iface)) ?
		ceNativeCtors[iface] : undefined;
	if (made !== undefined) {
	    el = made(args);
	    if (el !== null && el !== undefined &&
		typeof newTarget.prototype == 'object' &&
		newTarget.prototype !== null) {
		Object.setPrototypeOf(el, newTarget.prototype);
	    }
	    return el;
	}
	throw new TypeError('Illegal constructor');
    }

    ceSuppress++;
    try {
	el = globalThis.document.createElement(def.localName);
    } finally {
	ceSuppress--;
    }
    if (el === null || el === undefined) {
	throw new Error('unable to create <' + def.localName + '>');
    }
    if (def.localName !== def.name) {
	el.setAttribute('is', def.name);
    }
    if (typeof newTarget.prototype == 'object' &&
	newTarget.prototype !== null) {
	Object.setPrototypeOf(el, newTarget.prototype);
    }
    /* Created already-custom: the constructor body is running right now. */
    el[ceStateKey] = { def: def, state: 'custom', connected: false };
    return el;
};

var ceLifecycle = {
    connected: 'connectedCallback',
    disconnected: 'disconnectedCallback',
    adopted: 'adoptedCallback',
    attributeChanged: 'attributeChangedCallback'
};

/* The reactions only a form-associated definition (`static formAssociated =
 * true`) can have. Collected separately so that an ordinary definition that
 * happens to carry a method of one of these names does not get called back
 * for something it never opted into. */
var ceFormLifecycle = {
    formAssociated: 'formAssociatedCallback',
    formDisabled: 'formDisabledCallback',
    formReset: 'formResetCallback',
    formStateRestore: 'formStateRestoreCallback'
};

var ceRegistry = {
    define: function(name, ctor, options) {
	var localName, proto, callbacks = {}, observed = [], def, pending;
	var key, fn, list, i, doc, all, formAssociated;

	if (typeof ctor != 'function') {
	    throw new TypeError('custom element constructor is not callable');
	}
	name = String(name);
	if (!ceValidName(name)) {
	    throw ceError('SyntaxError',
			  "'" + name + "' is not a valid custom element name");
	}
	if (ceDefsByName.has(name)) {
	    throw ceError('NotSupportedError',
			  "'" + name + "' has already been defined");
	}
	if (ceDefsByCtor.has(ctor)) {
	    throw ceError('NotSupportedError',
			  'this constructor has already been used');
	}

	localName = name;
	if (options !== undefined && options !== null &&
	    options.extends !== undefined && options.extends !== null) {
	    localName = String(options.extends);
	    if (ceValidName(localName)) {
		throw ceError('NotSupportedError',
			      "'" + localName + "' is a custom element name, " +
			      'not a built-in element');
	    }
	}

	proto = ctor.prototype;
	if (typeof proto != 'object' || proto === null) {
	    throw new TypeError('constructor prototype is not an object');
	}

	for (key in ceLifecycle) {
	    fn = proto[ceLifecycle[key]];
	    if (fn === undefined || fn === null) {
		continue;
	    }
	    if (typeof fn != 'function') {
		throw new TypeError(ceLifecycle[key] + ' is not a function');
	    }
	    callbacks[key] = fn;
	}

	formAssociated = (ctor.formAssociated === true);
	if (formAssociated) {
	    for (key in ceFormLifecycle) {
		fn = proto[ceFormLifecycle[key]];
		if (fn === undefined || fn === null) {
		    continue;
		}
		if (typeof fn != 'function') {
		    throw new TypeError(
			ceFormLifecycle[key] + ' is not a function');
		}
		callbacks[key] = fn;
	    }
	}

	if (callbacks.attributeChanged !== undefined) {
	    list = ctor.observedAttributes;
	    if (list !== undefined && list !== null) {
		for (i = 0; i < list.length; i++) {
		    observed.push(String(list[i]));
		}
	    }
	}

	def = {
	    name: name,
	    localName: localName,
	    ctor: ctor,
	    callbacks: callbacks,
	    observed: observed,
	    formAssociated: formAssociated
	};
	ceDefsByName.set(name, def);
	ceDefsByCtor.set(ctor, def);

	/* From here on the binding must report reactions to us -- and it is
	 * told which attribute names are worth reporting. Everything not
	 * observed is dropped a few lines into ceAttributeChanged anyway, and
	 * the binding can drop it without wrapping the element and building
	 * three strings first: a Polymer page rewrites class/style/aria-* by
	 * the thousand, and that hook was the single hottest thing in the JS
	 * profile of youtube's home page. */
	if (ceNotify !== null) {
	    /* formDisabledCallback is not gated on observedAttributes, but
	     * the binding only reports the names it is given -- so ask for
	     * `disabled` on top of them. It stays out of def.observed, which
	     * is what attributeChangedCallback is filtered against. */
	    ceNotify(formAssociated ? observed.concat(['disabled']) : observed,
		     localName, (name !== localName) ? name : null);
	}

	/* Upgrade the elements the parser has already built. An upgrade runs
	 * page script, so the candidates are collected into an array first.
	 *
	 * Only elements whose localName is this definition's can be upgraded
	 * by it -- anything matching an earlier definition was upgraded when
	 * that definition landed, and later names have no definition yet --
	 * so ask the selector engine for exactly those and let ceUpgrade's
	 * full check (the state slot) sort out the handful that come back.
	 * One C walk per define instead of a JS walk of the whole document:
	 * youtube registers ~250 elements against a document of ~3700, and
	 * the tree walk here was 934k firstElementChild + 933k
	 * nextElementSibling + 935k localName crossings of the binding
	 * bridge, 21 s of the page's 99 s of JS. */
	doc = globalThis.document;
	if (doc && doc.documentElement) {
	    all = ceCandidates(doc, localName, (name !== localName) ? name : null);
	    for (i = 0; i < all.length; i++) {
		ceUpgrade(all[i], false);
	    }
	}

	pending = ceWhenDefined.get(name);
	if (pending !== undefined) {
	    ceWhenDefined.delete(name);
	    pending.resolve(ctor);
	}
    },

    get: function(name) {
	var def = ceDefsByName.get(String(name));
	return (def === undefined) ? undefined : def.ctor;
    },

    getName: function(ctor) {
	var def = ceDefsByCtor.get(ctor);
	return (def === undefined) ? null : def.name;
    },

    whenDefined: function(name) {
	var def, pending, resolve;
	name = String(name);
	if (!ceValidName(name)) {
	    return Promise.reject(
		ceError('SyntaxError',
			"'" + name + "' is not a valid custom element name"));
	}
	def = ceDefsByName.get(name);
	if (def !== undefined) {
	    return Promise.resolve(def.ctor);
	}
	pending = ceWhenDefined.get(name);
	if (pending === undefined) {
	    pending = {};
	    pending.promise = new Promise(function(res) { resolve = res; });
	    pending.resolve = resolve;
	    ceWhenDefined.set(name, pending);
	}
	return pending.promise;
    },

    upgrade: function(root) {
	var all, i;
	if (root === null || typeof root != 'object') {
	    return;
	}
	all = ceTree(root);
	for (i = 0; i < all.length; i++) {
	    ceUpgrade(all[i], false);
	}
    }
};

/* ---------------------------------------------------------------------
 * ElementInternals
 *
 * A custom element asks for one in its constructor and never gets it back
 * again, so a missing attachInternals() is not a degraded feature -- it is a
 * TypeError thrown out of the constructor, which marks the upgrade failed and
 * leaves the element inert for the life of the page. Red Hat's design system
 * builds every one of its components on an InternalsController whose first
 * line is `this.internals ??= this.element.attachInternals()`, so redhat.com
 * threw it 138 times: the whole primary navigation, its tabs and its tiles
 * never upgraded, and the page rendered as the server-side shadow markup with
 * nothing behind it.
 *
 * What is here:
 *  - ARIAMixin, as plain storage. Real browsers do NOT reflect these to
 *    attributes either (they set default semantics an author attribute
 *    overrides), so a page cannot tell the difference by looking at the DOM;
 *    what it loses is only what an accessibility tree would have made of it,
 *    and there is none.
 *  - form association: `form`, `labels`, `setFormValue()` and the validity
 *    surface. setFormValue() reaches the wire -- form.c asks ceFormValues()
 *    for a form's custom-element entries when it builds the submission.
 *  - `states`, a CustomStateSet. It stores; libcss has no `:state()`
 *    selector, so nothing selects on it yet.
 *
 * Not here: `setValidity()` does not block a native submit (the C submit path
 * validates the listed elements it knows), and File values are not carried --
 * a string or a FormData is.
 */

/* Shared across realms for the same reason ceStateKey is. */
var eiKey = (typeof Symbol == 'function' && Symbol.for) ?
	Symbol.for('netsurf.elementInternals') : '__ns_element_internals';

/* element -> { value, state } from the last setFormValue().
 *
 * On the ELEMENT under a cross-realm symbol, not in a per-realm WeakMap, for
 * exactly the reason ceStateKey and eiKey are: a same-origin frame borrows
 * its parent's heap, so `Element.prototype` -- and with it
 * `attachInternals` -- is a SHARED object, and the borrowed-heap branch of
 * js_newthread() deliberately hands the shared prototypes back to the owner
 * after the frame's own generics.js has run. So the setFormValue() a frame's
 * element calls is the PARENT realm's closure and writes into the parent's
 * map, while form.c asks the FRAME's global for ceFormValues and reads the
 * frame's own, which is empty. eiform.html in an iframe submitted
 * `?plain=p`: every setFormValue() lost, all four elements reported
 * `entry=none`, and the same page opened as a top-level document submitted
 * `?plain=p&cell=42&a=1&b=2` (2026-09-10). The registry may be per-realm;
 * what is recorded about a NODE may not be. */
var eiValueKey = (typeof Symbol == 'function' && Symbol.for) ?
	Symbol.for('netsurf.elementInternalsFormValue') :
	'__ns_element_internals_form_value';

var eiFormValues = {
    get: function(el) {
	return el[eiValueKey];
    },
    set: function(el, entry) {
	el[eiValueKey] = entry;
    },
    'delete': function(el) {
	el[eiValueKey] = undefined;
    }
};

/* ARIAMixin. Assigning a name not on this list still works -- these are only
 * the ones initialised to null, which is what a page reading before writing
 * expects to find. */
var eiAriaProps = [
    'role',
    'ariaActiveDescendantElement', 'ariaActivedescendant', 'ariaAtomic',
    'ariaAutoComplete', 'ariaBrailleLabel', 'ariaBrailleRoleDescription',
    'ariaBusy', 'ariaChecked', 'ariaColCount', 'ariaColIndex',
    'ariaColIndexText', 'ariaColSpan', 'ariaControlsElements', 'ariaCurrent',
    'ariaDescribedByElements', 'ariaDescription', 'ariaDetailsElements',
    'ariaDisabled', 'ariaErrorMessageElements', 'ariaExpanded',
    'ariaFlowToElements', 'ariaHasPopup', 'ariaHidden', 'ariaInvalid',
    'ariaKeyShortcuts', 'ariaLabel', 'ariaLabelledByElements', 'ariaLevel',
    'ariaLive', 'ariaModal', 'ariaMultiLine', 'ariaMultiSelectable',
    'ariaOrientation', 'ariaOwnsElements', 'ariaPlaceholder', 'ariaPosInSet',
    'ariaPressed', 'ariaReadOnly', 'ariaRelevant', 'ariaRequired',
    'ariaRoleDescription', 'ariaRowCount', 'ariaRowIndex', 'ariaRowIndexText',
    'ariaRowSpan', 'ariaSelected', 'ariaSetSize', 'ariaSort', 'ariaValueMax',
    'ariaValueMin', 'ariaValueNow', 'ariaValueText'
];

var eiValidityFlags = [
    'valueMissing', 'typeMismatch', 'patternMismatch', 'tooLong', 'tooShort',
    'rangeUnderflow', 'rangeOverflow', 'stepMismatch', 'badInput',
    'customError'
];

/* The <form> a form-associated element belongs to: the one its `form`
 * attribute names, else the nearest ancestor. Same rule the parser applies to
 * a built-in control, expressed against the live tree because a custom
 * element can be moved after it was upgraded. */
var eiFormOwner = function(el) {
    var id, owner, n;

    try {
	id = el.getAttribute('form');
    } catch (ignored) {
	id = null;
    }
    if (id !== null && id !== undefined && id !== '') {
	owner = globalThis.document &&
		globalThis.document.getElementById(String(id));
	return (owner && owner.tagName === 'FORM') ? owner : null;
    }

    for (n = el.parentNode; n !== null && n !== undefined; n = n.parentNode) {
	if (n.tagName === 'FORM') {
	    return n;
	}
    }
    return null;
};

/* The <label>s that name this element: an ancestor label, and every
 * `<label for>` carrying its id. */
var eiLabelsFor = function(el) {
    var out = [], id, all, i, n;

    for (n = el.parentNode; n !== null && n !== undefined; n = n.parentNode) {
	if (n.tagName === 'LABEL') {
	    out.push(n);
	    break;
	}
    }

    try {
	id = el.getAttribute('id');
    } catch (ignored) {
	id = null;
    }
    if (id !== null && id !== undefined && id !== '' && globalThis.document &&
	typeof globalThis.document.querySelectorAll == 'function') {
	try {
	    all = globalThis.document.querySelectorAll(
		'label[for=' + JSON.stringify(String(id)) + ']');
	} catch (ignored) {
	    all = null;
	}
	for (i = 0; all && i < all.length; i++) {
	    if (out.indexOf(all[i]) === -1) {
		out.push(all[i]);
	    }
	}
    }
    return out;
};

/* CustomStateSet: a Set with the spec's name. The identifier is stored as
 * given; nothing selects on it until libcss learns `:state()`. */
var eiStateSet = function() {
    var s = new Set();
    return s;
};

var eiNotSupported = function(what) {
    return ceError('NotSupportedError', what);
};

/* Only a form-associated definition gets the form half; everything else
 * throws NotSupportedError on it, as the spec says. */
var eiRequireForm = function(internals) {
    if (internals._formAssociated !== true) {
	throw eiNotSupported(
	    'this element is not a form-associated custom element');
    }
};

function ElementInternals(el, def) {
    var i;

    this._element = el;
    this._formAssociated = (def !== null && def !== undefined &&
			    def.formAssociated === true);
    this._validity = {};
    this._validationMessage = '';
    this._validationAnchor = null;
    this.states = eiStateSet();

    for (i = 0; i < eiAriaProps.length; i++) {
	this[eiAriaProps[i]] = null;
    }
}

Object.defineProperty(ElementInternals.prototype, 'shadowRoot', {
    configurable: true, enumerable: true,
    get: function() {
	/* Only a root the element itself attached, never one the page opened
	 * with attachShadow({mode:'open'}) -- but this engine keeps no
	 * distinction, so the honest answer is whatever the element has. */
	return this._element ? (this._element.shadowRoot || null) : null;
    }
});

Object.defineProperty(ElementInternals.prototype, 'form', {
    configurable: true, enumerable: true,
    get: function() {
	eiRequireForm(this);
	return eiFormOwner(this._element);
    }
});

Object.defineProperty(ElementInternals.prototype, 'labels', {
    configurable: true, enumerable: true,
    get: function() {
	eiRequireForm(this);
	return eiLabelsFor(this._element);
    }
});

Object.defineProperty(ElementInternals.prototype, 'willValidate', {
    configurable: true, enumerable: true,
    get: function() {
	var el = this._element;
	eiRequireForm(this);
	if (el.hasAttribute && (el.hasAttribute('disabled') ||
				el.hasAttribute('readonly'))) {
	    return false;
	}
	return true;
    }
});

Object.defineProperty(ElementInternals.prototype, 'validity', {
    configurable: true, enumerable: true,
    get: function() {
	var v = {}, i, any = false, name;

	eiRequireForm(this);
	for (i = 0; i < eiValidityFlags.length; i++) {
	    name = eiValidityFlags[i];
	    v[name] = this._validity[name] === true;
	    if (v[name]) {
		any = true;
	    }
	}
	v.valid = !any;
	return v;
    }
});

Object.defineProperty(ElementInternals.prototype, 'validationMessage', {
    configurable: true, enumerable: true,
    get: function() {
	eiRequireForm(this);
	return this._validationMessage;
    }
});

ElementInternals.prototype.setFormValue = function(value, state) {
    eiRequireForm(this);
    eiFormValues.set(this._element, {
	value: (value === undefined) ? null : value,
	state: (state === undefined) ? null : state
    });
};

ElementInternals.prototype.setValidity = function(flags, message, anchor) {
    var i, name, any = false;

    eiRequireForm(this);
    if (arguments.length === 0) {
	throw new TypeError('setValidity requires at least one argument');
    }

    this._validity = {};
    if (flags !== null && flags !== undefined) {
	for (i = 0; i < eiValidityFlags.length; i++) {
	    name = eiValidityFlags[i];
	    if (flags[name] === true) {
		this._validity[name] = true;
		any = true;
	    }
	}
    }

    if (any && (message === undefined || String(message) === '')) {
	this._validity = {};
	throw new TypeError(
	    'setValidity needs a message when a flag is set');
    }

    this._validationMessage = any ? String(message) : '';
    this._validationAnchor = (anchor === undefined) ? null : anchor;
};

/* Fires `invalid` at the element when it is not valid, which is what the spec
 * makes observable here; there is no validation UI to report to, so
 * reportValidity() is the same check. */
ElementInternals.prototype.checkValidity = function() {
    var ev;

    eiRequireForm(this);
    if (this.validity.valid) {
	return true;
    }
    try {
	ev = new globalThis.Event('invalid',
				  { bubbles: false, cancelable: true });
	this._element.dispatchEvent(ev);
    } catch (ignored) {
    }
    return false;
};

ElementInternals.prototype.reportValidity = function() {
    return this.checkValidity();
};

/* Element.attachInternals(), per the spec's exceptions: an element with no
 * custom element definition has no internals to attach, and asking twice is
 * an error rather than a second object -- both are conditions libraries
 * feature-test on. */
var eiAttach = function() {
    var st = this[ceStateKey];

    if (st === undefined || st === null || st.def === undefined) {
	throw eiNotSupported(
	    'attachInternals() called on a non-custom element');
    }
    if (this[eiKey] !== undefined && this[eiKey] !== null) {
	throw eiNotSupported('attachInternals() has already been called');
    }
    this[eiKey] = new ElementInternals(this, st.def);
    return this[eiKey];
};

/* The name/value pairs a form's form-associated custom elements contribute,
 * flattened into [name, value, name, value, ...].
 *
 * Called from form_dom_to_data() (html/form.c), which builds the submission
 * from the form's `elements` collection -- and libdom's collection holds the
 * listed elements only, so a custom element is invisible to it however
 * associated it is. Entries land after the built-in controls rather than in
 * tree order; no encoding here depends on the order, and interleaving them
 * would mean walking the tree a second time.
 *
 * An element with no name, no setFormValue() call, or a null value
 * contributes nothing -- the spec's "not a submittable value".
 */
var ceFormValuesFor = function(form) {
    var out = [];
    var seen = new Set();

    if (form === null || typeof form != 'object') {
	return out;
    }

    var push = function(el) {
	var entry, val, fd, it, pair, name;

	if (seen.has(el)) {
	    return;
	}
	seen.add(el);

	entry = eiFormValues.get(el);
	if (entry === undefined || entry.value === null ||
	    entry.value === undefined) {
	    return;
	}
	if (eiFormOwner(el) !== form) {
	    return;
	}
	if (el.hasAttribute && el.hasAttribute('disabled')) {
	    return;
	}

	val = entry.value;

	/* A FormData carries its own names and replaces the element's. */
	fd = globalThis.FormData;
	if (fd !== undefined && val instanceof fd &&
	    typeof val.entries == 'function') {
	    it = val.entries();
	    for (pair = it.next(); !pair.done; pair = it.next()) {
		if (typeof pair.value[1] == 'string') {
		    out.push(String(pair.value[0]), pair.value[1]);
		}
	    }
	    return;
	}

	name = el.getAttribute ? el.getAttribute('name') : null;
	if (name === null || name === undefined || name === '') {
	    return;
	}
	/* A File has no textual submission value here. */
	if (typeof val != 'string' && typeof val != 'number' &&
	    typeof val != 'boolean') {
	    return;
	}
	out.push(String(name), String(val));
    };

    /* The candidates are exactly the elements setFormValue() was called on,
     * and that is a WeakMap -- not enumerable. So walk the elements the
     * form-associated definitions claim: one C selector call per such
     * definition, and a page with none pays nothing. */
    ceDefsByName.forEach(function(def) {
	var all, j;

	if (def.formAssociated !== true) {
	    return;
	}
	all = ceCandidates(globalThis.document, def.localName,
			   (def.name !== def.localName) ? def.name : null);
	for (j = 0; j < all.length; j++) {
	    push(all[j]);
	}
    });

    return out;
};

/* A form was reset: every form-associated custom element in it hears
 * formResetCallback(), and its submission value is dropped. */
var ceFormResetFor = function(form) {
    if (form === null || typeof form != 'object') {
	return;
    }

    ceDefsByName.forEach(function(def) {
	var all, j, el, st;

	if (def.formAssociated !== true) {
	    return;
	}
	all = ceCandidates(globalThis.document, def.localName,
			   (def.name !== def.localName) ? def.name : null);
	for (j = 0; j < all.length; j++) {
	    el = all[j];
	    if (eiFormOwner(el) !== form) {
		continue;
	    }
	    eiFormValues.delete(el);
	    st = el[ceStateKey];
	    if (st === undefined || st === null || st.state !== 'custom' ||
		def.callbacks.formReset === undefined) {
		continue;
	    }
	    ceInvoke(el, def.callbacks.formReset, [],
		     def.name + '.formResetCallback');
	}
    });
};

/* An interface object: constructible only through a custom element that
 * extends it, with the bound prototype hung off it so that `instanceof` and
 * `class X extends HTMLElement` both work. */
/* WebIDL puts an interface's constants on the interface object as well as on
 * the interface prototype object, and script overwhelmingly writes the first
 * spelling: `Node.ELEMENT_NODE`, not `Node.prototype.ELEMENT_NODE`.
 *
 * The interface objects the bindings publish carry them, but the ones built
 * here replace those wholesale -- so every constant vanished the moment
 * generics loaded. Nothing throws on a missing one either, because it reads as
 * undefined and a comparison against undefined is legal: Bootstrap 5's
 * isDisabled() is `el.nodeType !== Node.ELEMENT_NODE || ...`, which quietly
 * declared every element disabled and left every dropdown, modal and collapse
 * on the page dead with an empty log.
 *
 * Read through descriptors: enumerating values would invoke the prototype's
 * accessors, and a getter called on the bare prototype has no node behind it.
 */
var ceCopyConstants = function(f, proto) {
    var names, i, name, d;

    try {
	names = Object.getOwnPropertyNames(proto);
    } catch (ignored) {
	return;
    }

    for (i = 0; i < names.length; i++) {
	name = names[i];
	/* WebIDL spells constants SCREAMING_SNAKE_CASE, and nothing else on
	 * a bound prototype is shaped that way. */
	if (!/^[A-Z][A-Z0-9_]*$/.test(name)) {
	    continue;
	}
	d = Object.getOwnPropertyDescriptor(proto, name);
	if (!d || typeof d.value != 'number') {
	    continue;
	}
	try {
	    Object.defineProperty(f, name, {
		value: d.value, writable: false,
		enumerable: true, configurable: true
	    });
	} catch (ignored2) {
	}
    }
};

/* WebIDL interfaces whose constructor is real, spelled out with the factory
 * method the bindings already have.
 *
 * ceMakeInterface() below hands every unbound interface the same stub, and
 * that stub throws "Illegal constructor" for anything that is not a
 * registered custom element -- which is right for HTMLDivElement and wrong
 * for the handful of interfaces the DOM spec says you may simply `new`.
 * `new DocumentFragment()` is the one that costs pages: React builds one to
 * hold a subtree before committing it, so the throw escaped the render and
 * vimeo.com replaced its whole homepage with "Application error: a
 * client-side exception has occurred".
 *
 * The interface object keeps its identity either way -- only the [[Construct]]
 * behaviour changes -- so instanceof and the prototype chain are untouched,
 * and `class Foo extends DocumentFragment` works because the object is
 * re-prototyped to new.target the same way an upgraded element is. */
var ceNativeCtors = {
    DocumentFragment: function() {
	return globalThis.document.createDocumentFragment();
    },
    Text: function(args) {
	return globalThis.document.createTextNode(
	    (args && args.length > 0) ? String(args[0]) : '');
    },
    Comment: function(args) {
	return globalThis.document.createComment(
	    (args && args.length > 0) ? String(args[0]) : '');
    },
    Range: function() {
	return globalThis.document.createRange();
    }
};

/* Every Event interface is constructible in the DOM -- `new UIEvent(...)`,
 * `new KeyboardEvent(...)`, `new SecurityPolicyViolationEvent(...)` -- but
 * only Event, CustomEvent, MouseEvent and PointerEvent were spelled out
 * below, so the rest fell through to ceMakeInterface()'s stub and threw
 * "Illegal constructor". transcend-cdn's airgap.js on vimeo.com builds one of
 * each to find out where `isTrusted` lives:
 *
 *     const isTrustedGetter = (getOwnPropertyDescriptor(new C(type),
 *                                                       "isTrusted") || fallback).get
 *
 * with C in turn Event, UIEvent and SecurityPolicyViolationEvent -- so the
 * second of the three killed the bundle.
 *
 * There is only one kind of event object underneath (document.createEvent
 * gives a dom_event), so an interface is built by making a base Event and
 * re-prototyping it, exactly as CustomEvent does.
 *
 * What that costs, and why the shadowing below is not optional: an accessor
 * inherited from the re-prototyped interface runs a binding getter against a
 * dom_event that is NOT of its type, and in this port that does not fail --
 * it calls the wrong native method. So every accessor the interface adds over
 * Event gets an own data property: the init dictionary's value where it gave
 * one, null where it did not. Nothing is left to reach a bound getter that
 * would misread the event.
 */
var evEventAccessors = function(proto, eventProto) {
    var out = [], seen = {}, p = proto, names, d, i;

    while (p !== null && p !== undefined && p !== eventProto &&
	   p !== Object.prototype) {
	try {
	    names = Object.getOwnPropertyNames(p);
	} catch (ignored) {
	    break;
	}
	for (i = 0; i < names.length; i++) {
	    if (names[i] === 'constructor' ||
		Object.prototype.hasOwnProperty.call(seen, names[i])) {
		continue;
	    }
	    d = Object.getOwnPropertyDescriptor(p, names[i]);
	    if (!d || typeof d.get != 'function') {
		continue;
	    }
	    seen[names[i]] = true;
	    out.push(names[i]);
	}
	p = Object.getPrototypeOf(p);
    }
    return out;
};

/* Does this prototype descend from Event's? Checked rather than matched on
 * the name, so an interface that merely ends in "Event" without being one
 * does not get an event constructor. */
var evIsEventProto = function(proto, eventProto) {
    var p = proto;

    if (!eventProto) {
	return false;
    }
    while (p !== null && p !== undefined) {
	if (p === eventProto) {
	    return true;
	}
	p = Object.getPrototypeOf(p);
    }
    return false;
};

var ceMakeEventInterface = function(G, name, proto, eventProto) {
    var shadow = evEventAccessors(proto, eventProto);
    var f = function(type, init) {
	var e, i, j, key;

	if (type === undefined) {
	    throw new TypeError('an event type is required');
	}
	i = init || {};
	e = G.document.createEvent('Event');
	e.initEvent(String(type), !!i.bubbles, !!i.cancelable);
	{
	    var target = evTargetProto(new.target, f, proto);
	    if (Object.getPrototypeOf(e) !== target) {
		Object.setPrototypeOf(e, target);
	    }
	}
	for (j = 0; j < shadow.length; j++) {
	    key = shadow[j];
	    try {
		Object.defineProperty(e, key, {
		    value: (i[key] === undefined) ? null : i[key],
		    writable: true, enumerable: true, configurable: true
		});
	    } catch (ignored) {
	    }
	}
	return e;
    };

    try {
	Object.defineProperty(f, 'name', { value: name, configurable: true });
    } catch (ignored) {
    }
    f.prototype = proto;
    try {
	Object.defineProperty(proto, 'constructor',
			      { value: f, writable: true, configurable: true });
    } catch (ignored) {
    }
    ceCopyConstants(f, proto);
    return f;
};

var ceMakeInterface = function(name, proto) {
    var f = function() { return ceConstruct(new.target, name, arguments); };
    try {
	Object.defineProperty(f, 'name', { value: name, configurable: true });
    } catch (ignored) {
    }
    f.prototype = proto;
    try {
	Object.defineProperty(proto, 'constructor',
			      { value: f, writable: true, configurable: true });
    } catch (ignored) {
    }
    ceCopyConstants(f, proto);
    return f;
};

/* `new EventTarget()` -- DOM 2.7. A bare event target is not a node, so the
 * bound prototype's native addEventListener/dispatchEvent have nothing to
 * work on; the three methods are wrapped here and answer such an object out
 * of a plain JS listener table, passing everything else straight through to
 * the binding.
 *
 * `class Foo extends EventTarget` is how a framework gives a plain object an
 * event bus, and going through the generic ceMakeInterface() stub -- which
 * only knows how to build registered custom ELEMENTS -- threw "Illegal
 * constructor" instead. That killed hotels.com outright: its bernie.js
 * framework subclasses EventTarget while app.js is still initialising, so
 * the exception escaped the whole 389K bundle and the page kept the
 * server-rendered markup with nothing wired up behind it.
 */
var etKey = '__nsEventTargetListeners';

var etIsPlain = function(o) {
    return o !== null && typeof o == 'object' &&
	    Object.prototype.hasOwnProperty.call(o, etKey);
};

/* One listener entry matches another when callback and capture agree; the
 * rest of the options are not part of a listener's identity (DOM 2.7.1). */
var etCapture = function(opts) {
    if (typeof opts == 'boolean') {
	return opts;
    }
    return !!(opts && opts.capture);
};

/* The options dictionary, converted the way WebIDL converts it: once, up
 * front, before anything looks at the callback, reading capture and then
 * (for add) once, passive, signal -- inherited members first, own members in
 * name order. The classic feature test
 *
 *     addEventListener("test", null, {get passive() { ok = true; }})
 *
 * relies on exactly that: the getter runs although the listener is null.
 * Here it never ran (the null check came first), so every such test said
 * "no passive listeners" -- which no Firefox says, and which google.com/
 * search's BotGuard checks. The flat copy is what goes on, so a getter runs
 * once, as it does in Firefox, whichever path handles the call. */
var etReadOpts = function(opts, add) {
    var o;

    if (opts === null || opts === undefined ||
	(typeof opts != 'object' && typeof opts != 'function')) {
	return opts;
    }
    o = { capture: !!opts.capture };
    if (add) {
	o.once = !!opts.once;
	o.passive = opts.passive;
	if (o.passive !== undefined) {
	    o.passive = !!o.passive;
	}
	o.signal = opts.signal;
    }
    return o;
};

var etInstallEventTarget = function(G, proto) {
    var nativeAdd, nativeRemove, nativeDispatch, f;

    if (typeof proto != 'object' || proto === null) {
	return undefined;
    }

    /* As in ceInstall: only the Window-init "Bad constructor" stub, which
     * carries exactly this prototype, is ours to replace. */
    if (G.EventTarget !== undefined &&
	!(typeof G.EventTarget == 'function' &&
	  G.EventTarget.prototype === proto)) {
	return undefined;
    }

    nativeAdd = proto.addEventListener;
    nativeRemove = proto.removeEventListener;
    nativeDispatch = proto.dispatchEvent;

    if (typeof nativeAdd != 'function' ||
	typeof nativeRemove != 'function' ||
	typeof nativeDispatch != 'function') {
	return undefined;
    }

    /* The bound methods may be non-writable, so go through
     * defineProperty and keep the natives if even that is refused --
     * a bare EventTarget is then no worse off than before. */
    var etDefine = function(name, fn) {
	try {
	    Object.defineProperty(proto, name, {
		value: fn, writable: true,
		enumerable: false, configurable: true
	    });
	    return proto[name] === fn;
	} catch (ignored) {
	    return false;
	}
    };

    var etAdd = function(type, cb, opts) {
	var table, list, capture, i;

	if (arguments.length > 2) {
	    opts = etReadOpts(opts, true);
	}
	if (!etIsPlain(this)) {
	    return arguments.length > 2 ?
		nativeAdd.call(this, type, cb, opts) :
		nativeAdd.apply(this, arguments);
	}
	if (cb === null || cb === undefined) {
	    return undefined;
	}

	table = this[etKey];
	type = String(type);
	list = table[type] || (table[type] = []);
	capture = etCapture(opts);

	for (i = 0; i < list.length; i++) {
	    if (list[i].cb === cb && list[i].capture === capture) {
		return undefined;
	    }
	}
	list.push({
	    cb: cb,
	    capture: capture,
	    once: !!(opts && typeof opts == 'object' && opts.once)
	});
	return undefined;
    };

    var etRemove = function(type, cb, opts) {
	var table, list, capture, i;

	if (arguments.length > 2) {
	    opts = etReadOpts(opts, false);
	}
	if (!etIsPlain(this)) {
	    return arguments.length > 2 ?
		nativeRemove.call(this, type, cb, opts) :
		nativeRemove.apply(this, arguments);
	}

	table = this[etKey];
	list = table[String(type)];
	if (list === undefined) {
	    return undefined;
	}
	capture = etCapture(opts);

	for (i = 0; i < list.length; i++) {
	    if (list[i].cb === cb && list[i].capture === capture) {
		list.splice(i, 1);
		return undefined;
	    }
	}
	return undefined;
    };

    var etDispatch = function(ev) {
	var table, list, i, entry, shadow;

	if (!etIsPlain(this)) {
	    return nativeDispatch.apply(this, arguments);
	}
	if (ev === null || typeof ev != 'object') {
	    throw new TypeError('an event is required');
	}

	/* target/currentTarget are read-only accessors on a bound Event, so
	 * they are shadowed rather than assigned. A plain object literal
	 * used as an event -- which is what a framework's own event bus
	 * usually passes -- takes them directly. */
	shadow = function(name, value) {
	    try {
		Object.defineProperty(ev, name, {
		    value: value, writable: true,
		    enumerable: true, configurable: true
		});
	    } catch (ignored) {
	    }
	};
	shadow('target', this);
	shadow('currentTarget', this);

	table = this[etKey];
	list = table[String(ev.type)];
	if (list !== undefined) {
	    /* A copy: a listener is free to add or remove listeners, and
	     * only the set present when dispatch began is called. */
	    list = list.slice(0);
	    for (i = 0; i < list.length; i++) {
		entry = list[i];
		if (entry.once) {
		    this.removeEventListener(ev.type, entry.cb,
					     entry.capture);
		}
		try {
		    if (typeof entry.cb == 'function') {
			entry.cb.call(this, ev);
		    } else if (entry.cb !== null &&
			       typeof entry.cb == 'object' &&
			       typeof entry.cb.handleEvent == 'function') {
			entry.cb.handleEvent.call(entry.cb, ev);
		    }
		} catch (e) {
		    /* DOM 2.9: a throwing listener is reported and the
		     * rest still run. Nothing here to report it to. */
		}
	    }
	}

	shadow('currentTarget', null);
	return !ev.defaultPrevented;
    };

    if (etDefine('addEventListener', etAdd) === false ||
	etDefine('removeEventListener', etRemove) === false ||
	etDefine('dispatchEvent', etDispatch) === false) {
	return undefined;
    }

    f = function() {
	var nt = new.target;
	var target = (nt !== undefined && nt !== null &&
		      typeof nt.prototype == 'object' &&
		      nt.prototype !== null) ? nt.prototype : proto;
	var o = Object.create(target);

	/* Non-enumerable so that the table does not show up in
	 * Object.keys() or a JSON round-trip of the subclass. */
	try {
	    Object.defineProperty(o, etKey, {
		value: {}, writable: true,
		enumerable: false, configurable: true
	    });
	} catch (ignored) {
	    o[etKey] = {};
	}
	return o;
    };

    try {
	Object.defineProperty(f, 'name',
			      { value: 'EventTarget', configurable: true });
    } catch (ignored) {
    }
    f.prototype = proto;
    try {
	Object.defineProperty(proto, 'constructor',
			      { value: f, writable: true, configurable: true });
    } catch (ignored) {
    }
    ceCopyConstants(f, proto);

    try {
	Object.defineProperty(G, 'EventTarget', {
	    value: f, writable: true,
	    enumerable: false, configurable: true
	});
    } catch (ignored) {
	G.EventTarget = f;
    }

    return f;
};

/* Event and CustomEvent are constructible: custom elements are expected to
 * report themselves with `dispatchEvent(new CustomEvent(...))`, and the only
 * way to build an event here is document.createEvent(). */
/* The prototype a constructor call should leave on the event: new.target's
 * when the call came through a subclass, the interface's own otherwise.
 *
 * `class X extends CustomEvent { respondWith(v) {...} }` is how nytimes.com
 * passes answers around (nyt:universal-context:get:* events, betamax); its
 * super() lands in the constructors below, which hand back an object they
 * built and re-prototyped to CustomEvent.prototype -- and a constructor
 * that returns an object overrides `this`, so the listener's `e` had no
 * respondWith and every such event threw. */
var evTargetProto = function(nt, f, proto) {
    if (nt && nt !== f && nt.prototype &&
	typeof nt.prototype === 'object') {
	return nt.prototype;
    }
    return proto;
};

var ceInstallEvents = function(G, eventProto, customProto, mouseProto,
			       pointerProto) {
    var build = function(type, init) {
	var e;
	if (type === undefined) {
	    throw new TypeError('an event type is required');
	}
	e = G.document.createEvent('Event');
	e.initEvent(String(type),
		    !!(init && init.bubbles), !!(init && init.cancelable));
	return e;
    };

    /* As in ceInstall: the names are already taken by the Window-init
     * stubs, which are recognised by their prototype and replaced. */
    var isStub = function(cur, proto) {
	return cur === undefined ||
		(typeof cur == 'function' && cur.prototype === proto);
    };

    if (isStub(G.Event, eventProto) && eventProto) {
	G.Event = (function(proto) {
	    var f = function(type, init) {
		var e = build(type, init);
		var target = evTargetProto(new.target, f, proto);
		if (Object.getPrototypeOf(e) !== target) {
		    Object.setPrototypeOf(e, target);
		}
		return e;
	    };
	    f.prototype = proto;
	    try {
		Object.defineProperty(proto, 'constructor',
			{ value: f, writable: true, configurable: true });
	    } catch (ignored) {
	    }
	    ceCopyConstants(f, proto);
	    return f;
	})(eventProto);
    }

    if (isStub(G.CustomEvent, customProto) && customProto) {
	G.CustomEvent = (function(proto) {
	    var f = function(type, init) {
		var e = build(type, init);
		/* `detail` is an accessor on the bound prototype with no
		 * setter behind it, so it has to be shadowed. */
		Object.defineProperty(e, 'detail', {
		    value: (init && init.detail !== undefined) ?
			    init.detail : null,
		    writable: true, enumerable: true, configurable: true
		});
		Object.setPrototypeOf(e, evTargetProto(new.target, f, proto));
		return e;
	    };
	    f.prototype = proto;
	    try {
		Object.defineProperty(proto, 'constructor',
			{ value: f, writable: true, configurable: true });
	    } catch (ignored) {
	    }
	    ceCopyConstants(f, proto);
	    return f;
	})(customProto);
    }

    /* A dom_mouse_event filled from an init dictionary, wrapped as `iface`
     * (MouseEvent or PointerEvent: the wrapper's class is fixed when
     * createEvent() makes it, and PointerEvent's accessors need theirs). */
    var mouseBuild = function(iface, type, init) {
	var e, i;
	if (type === undefined) {
	    throw new TypeError('an event type is required');
	}
	i = init || {};
	e = G.document.createEvent(iface);
	e.initMouseEvent(String(type), !!i.bubbles, !!i.cancelable,
			 null, i.detail | 0,
			 i.screenX | 0, i.screenY | 0,
			 i.clientX | 0, i.clientY | 0,
			 !!i.ctrlKey, !!i.altKey, !!i.shiftKey,
			 !!i.metaKey, i.button | 0,
			 (i.relatedTarget !== undefined &&
			  i.relatedTarget !== null) ?
				 i.relatedTarget : undefined);
	/* `buttons` has no initMouseEvent() slot; shadow it, as the
	 * CustomEvent path does with `detail`. */
	if (i.buttons !== undefined) {
	    try {
		Object.defineProperty(e, 'buttons', {
		    value: i.buttons | 0, writable: true,
		    enumerable: true, configurable: true
		});
	    } catch (ignored) {
	    }
	}
	return e;
    };

    /* MouseEvent: `el.dispatchEvent(new MouseEvent('click', {clientX: ...}))`
     * is how scripts drive their own UI, and how test harnesses drive ours.
     * createEvent('MouseEvent') returns a real dom_mouse_event -- already
     * carrying this prototype -- so initMouseEvent() can fill it in. */
    if (isStub(G.MouseEvent, mouseProto) && mouseProto) {
	G.MouseEvent = (function(proto) {
	    var f = function(type, init) {
		var e = mouseBuild('MouseEvent', type, init);
		{
		    var target = evTargetProto(new.target, f, proto);
		    if (Object.getPrototypeOf(e) !== target) {
			Object.setPrototypeOf(e, target);
		    }
		}
		return e;
	    };
	    f.prototype = proto;
	    try {
		Object.defineProperty(proto, 'constructor',
			{ value: f, writable: true, configurable: true });
	    } catch (ignored) {
	    }
	    ceCopyConstants(f, proto);
	    return f;
	})(mouseProto);
    }

    /* PointerEvent: built on the MouseEvent path, since the underlying event
     * is the same dom_mouse_event. Everything the pointer adds is read off
     * the prototype as a constant, so an init dictionary that overrides one
     * has to shadow it with an own property -- the same trick CustomEvent
     * uses for `detail`. */
    if (isStub(G.PointerEvent, pointerProto) && pointerProto && G.MouseEvent) {
	G.PointerEvent = (function(proto) {
	    var fields = ['pointerId', 'width', 'height', 'pressure',
			  'tangentialPressure', 'tiltX', 'tiltY', 'twist',
			  'pointerType', 'isPrimary'];
	    var f = function(type, init) {
		var e, i, j, name;
		i = init || {};
		e = mouseBuild('PointerEvent', type, i);
		for (j = 0; j < fields.length; j++) {
		    name = fields[j];
		    if (i[name] === undefined) {
			continue;
		    }
		    try {
			Object.defineProperty(e, name, {
			    value: i[name], writable: true,
			    enumerable: true, configurable: true
			});
		    } catch (ignored) {
		    }
		}
		Object.setPrototypeOf(e, evTargetProto(new.target, f, proto));
		return e;
	    };
	    f.prototype = proto;
	    try {
		Object.defineProperty(proto, 'constructor',
			{ value: f, writable: true, configurable: true });
	    } catch (ignored) {
	    }
	    ceCopyConstants(f, proto);
	    return f;
	})(pointerProto);
    }

    /* SubmitEvent is what lets a page tell "this form was submitted" from
     * "something was clicked", and the name being absent is a ReferenceError
     * that takes the whole listener with it -- chatgpt.com's pre-hydration
     * guard opens with
     * `e instanceof SubmitEvent && e.submitter != null ? e.submitter : e.target`
     * and threw on every click in the page.
     *
     * There is no dom_submit_event behind it: the core fires a plain Event at
     * the form, so the brand check is answered from the event's type through
     * Symbol.hasInstance rather than from the prototype chain. `submitter` is
     * whatever the constructing script passed, and null on the core's own
     * event -- form submission here never names a button. */
    if (G.SubmitEvent === undefined && eventProto) {
	G.SubmitEvent = (function(proto) {
	    var sp = Object.create(proto);
	    var f = function(type, init) {
		var e = build(type, init);
		Object.defineProperty(e, 'submitter', {
		    value: (init && init.submitter) ? init.submitter : null,
		    writable: true, enumerable: true, configurable: true
		});
		Object.setPrototypeOf(e, sp);
		return e;
	    };
	    f.prototype = sp;
	    try {
		Object.defineProperty(sp, 'constructor',
			{ value: f, writable: true, configurable: true });
		Object.defineProperty(sp, 'submitter',
			{ value: null, writable: true, configurable: true });
	    } catch (ignored) {
	    }
	    if (typeof Symbol == 'function' && Symbol.hasInstance) {
		try {
		    Object.defineProperty(f, Symbol.hasInstance, {
			value: function(o) {
			    return o !== null && typeof o == 'object' &&
				    proto.isPrototypeOf(o) &&
				    o.type === 'submit';
			},
			configurable: true
		    });
		} catch (ignored) {
		}
	    }
	    ceCopyConstants(f, proto);
	    return f;
	})(eventProto);
    }
};

return {
    /* Install the interface objects and the custom element registry.
     *
     * `protos` maps interface name to the bound prototype object; `notify`
     * is called from every customElements.define() with that definition's
     * observedAttributes, so that the binding pays for reaction reporting
     * only on pages that use custom elements, and within those only for the
     * attribute names something actually observes.
     */
    ceInstall: function(protos, notify) {
	var G = globalThis;
	var ctors = [];
	var name, proto, f, i, j, parent;

	ceNotify = (typeof notify == 'function') ? notify : null;

	/* Object.prototype.toString() is a live feature test in the wild, not
	 * just a debugging aid: tippy.js decides whether it was handed an
	 * element with {}.toString.call(x).indexOf('Element]') > -1, and does
	 * the same for NodeList and MouseEvent. Without Symbol.toStringTag
	 * every bound object stringifies as "[object Object]", tippy() decides
	 * it got no targets and returns undefined, and Gitea dies reading
	 * .props off it. Tagging the prototypes is the whole fix, and it makes
	 * every other library's brand check work too. */
	if (typeof Symbol == 'function' && Symbol.toStringTag) {
	    for (name in protos) {
		proto = protos[name];
		if (typeof proto != 'object' || proto === null) {
		    continue;
		}
		try {
		    Object.defineProperty(proto, Symbol.toStringTag, {
			value: name, writable: false,
			enumerable: false, configurable: true
		    });
		} catch (ignored) {
		}
	    }
	}

	/* Before the loop below, so that its interface object joins `ctors`
	 * and Node/XMLHttpRequest inherit their statics through it. */
	f = etInstallEventTarget(G, protos.EventTarget);
	if (f !== undefined) {
	    ctors.push(f);
	}

	for (name in protos) {
	    proto = protos[name];
	    if (typeof proto != 'object' || proto === null) {
		continue;
	    }
	    /* Window init has already published every interface name as a
	     * "Bad constructor" stub (dukky_inject_not_ctr). A stub is
	     * recognisable by carrying exactly the bound prototype, and is
	     * ours to replace; anything else claimed the name for real. */
	    if (G[name] !== undefined &&
		!(typeof G[name] == 'function' && G[name].prototype === proto)) {
		continue;
	    }
	    if (name === 'Event' || name === 'CustomEvent' ||
		name === 'MouseEvent' || name === 'PointerEvent' ||
		name === 'EventTarget') {
		continue; /* constructible, handled below */
	    }
	    f = evIsEventProto(proto, protos.Event) ?
		    ceMakeEventInterface(G, name, proto, protos.Event) :
		    ceMakeInterface(name, proto);
	    ctors.push(f);
	    try {
		Object.defineProperty(G, name, {
		    value: f, writable: true,
		    enumerable: false, configurable: true
		});
	    } catch (ignored) {
	    }
	}

	/* Mirror the prototype chain onto the interface objects, so that
	 * HTMLDivElement inherits from HTMLElement the way the platform
	 * says, and static members are found through it. */
	for (i = 0; i < ctors.length; i++) {
	    parent = Object.getPrototypeOf(ctors[i].prototype);
	    for (j = 0; j < ctors.length; j++) {
		if (i !== j && ctors[j].prototype === parent) {
		    Object.setPrototypeOf(ctors[i], ctors[j]);
		    break;
		}
	    }
	}

	/* HTMLDocument is a legacy alias of Document: the DOM spec keeps the
	 * name on Window pointing at the *same* interface object, so that
	 * `document instanceof HTMLDocument` and
	 * `HTMLDocument.prototype === Document.prototype` both hold. Scripts
	 * still reach for it -- a theme bundle patching HTMLDocument.prototype
	 * dies on a ReferenceError when the name is missing, taking the whole
	 * file with it. */
	if (typeof G.Document == 'function' &&
	    (G.HTMLDocument === undefined ||
	     (typeof G.HTMLDocument == 'function' &&
	      G.HTMLDocument.prototype === G.Document.prototype))) {
	    try {
		Object.defineProperty(G, 'HTMLDocument', {
		    value: G.Document, writable: true,
		    enumerable: false, configurable: true
		});
	    } catch (ignored) {
		G.HTMLDocument = G.Document;
	    }
	}

	ceInstallEvents(G, protos.Event, protos.CustomEvent, protos.MouseEvent,
			protos.PointerEvent);

	/* Element.attachInternals() and the ElementInternals interface object.
	 * The method goes on Element per the spec, with HTMLElement as the
	 * fallback for a build that does not publish Element's prototype --
	 * every custom element inherits from one or the other. */
	f = protos.Element || protos.HTMLElement;
	if (f) {
	    try {
		Object.defineProperty(f, 'attachInternals', {
		    value: eiAttach, writable: true,
		    enumerable: false, configurable: true
		});
	    } catch (ignored) {
		f.attachInternals = eiAttach;
	    }
	}
	/* `x instanceof ElementInternals` and the presence test
	 * `'ElementInternals' in window` are both live feature detects. */
	try {
	    Object.defineProperty(G, 'ElementInternals', {
		value: ElementInternals, writable: true,
		enumerable: false, configurable: true
	    });
	} catch (ignored) {
	    G.ElementInternals = ElementInternals;
	}

	try {
	    Object.defineProperty(G, 'customElements', {
		value: ceRegistry, writable: true,
		enumerable: false, configurable: true
	    });
	} catch (ignored) {
	    G.customElements = ceRegistry;
	}
    },

    /* document.createElement() made an element: upgrade it now, which is
     * what makes `document.createElement('x-foo')` come back upgraded. */
    ceCreated: function(el, is) {
	if (ceSuppress > 0 || el === null || typeof el != 'object') {
	    return;
	}
	if (is !== undefined && is !== null && is !== '') {
	    try {
		el.setAttribute('is', String(is));
	    } catch (ignored) {
	    }
	}
	ceUpgrade(el, false);
    },

    /* One element became connected.
     *
     * The binding reports each element of an inserted subtree separately and
     * only when some definition claims its name, so there is no walk and no
     * filtering left to do here. It used to take the subtree's root and walk
     * it -- three binding crossings per element, over every insertion the
     * page makes -- which was the single largest zone in youtube's profile.
     */
    ceConnected: function(el) {
	var st;
	if (el === null || typeof el != 'object') {
	    return;
	}
	st = el[ceStateKey];
	if (st === undefined || st === null) {
	    ceUpgrade(el, true);
	} else if (st.state === 'custom') {
	    ceConnectReaction(el, st);
	}
    },

    /* One element is about to leave the document. Removal has no
     * per-descendant event, so the binding walks the subtree itself -- in C,
     * and calls this only for the elements a definition claims. */
    ceDisconnected: function(el) {
	var st;
	if (el === null || typeof el != 'object') {
	    return;
	}
	st = el[ceStateKey];
	if (st !== undefined && st !== null && st.state === 'custom') {
	    ceDisconnectReaction(el, st);
	}
    },

    /* An attribute changed; oldValue/newValue are null when absent. */
    ceAttributeChanged: function(el, name, oldValue, newValue) {
	var st, def;
	if (el === null || typeof el != 'object') {
	    return;
	}
	st = el[ceStateKey];
	if (st === undefined || st === null || st.state !== 'custom') {
	    return;
	}
	def = st.def;

	if (name === 'disabled' && def.formAssociated === true &&
	    def.callbacks.formDisabled !== undefined &&
	    (oldValue === null) !== (newValue === null)) {
	    ceInvoke(el, def.callbacks.formDisabled, [newValue !== null],
		     def.name + '.formDisabledCallback');
	}

	if (def.callbacks.attributeChanged === undefined ||
	    def.observed.indexOf(name) === -1) {
	    return;
	}
	ceInvoke(el, def.callbacks.attributeChanged,
		 [name, oldValue, newValue, null],
		 def.name + '.attributeChangedCallback');
    },

    /* html/form.c asks for what the form-associated custom elements in a
     * form contribute to its submission, as [name, value, name, value, ...].
     * See ceFormValuesFor(). */
    ceFormValues: function(form) {
	try {
	    return ceFormValuesFor(form);
	} catch (e) {
	    ceReport('form values', e);
	    return [];
	}
    },

    /* A <form> was reset: drop the custom elements' submission values and
     * run their formResetCallback(). */
    ceFormReset: function(form) {
	try {
	    ceFormResetFor(form);
	} catch (e) {
	    ceReport('form reset', e);
	}
    },

    /* document.fonts, the CSS Font Loading API's FontFaceSet.
     *
     * The frontend draws with a fixed set of built-in fonts and cannot load
     * a webfont on demand, so the honest answer to every query is "there is
     * nothing left to load": load() and ready resolve immediately and
     * check() reports the font as usable. Pages use this to gate work on
     * fonts being ready -- Google's homepage calls document.fonts.load()
     * unguarded, so the property missing entirely threw before any of that
     * mattered.
     */
    makeFontFaceSet: function() {
	/* The set holds what the page put in it. Nothing here can reach the
	 * renderer, but membership is observable -- duolingo.com builds its
	 * faces with `new FontFace(...)`, adds them, and a later module walks
	 * document.fonts looking for the family it just registered. An always
	 * empty set answers "no" to that, which is a different lie from the
	 * one this shim is meant to tell. */
	var faces = [];

	function iterator(pairs) {
	    var i = 0;
	    var it = {
		next: function() {
		    if (i >= faces.length) {
			return { done: true, value: undefined };
		    }
		    var f = faces[i++];
		    return { done: false, value: pairs ? [f, f] : f };
		},
	    };
	    it[Symbol.iterator] = function() { return it; };
	    return it;
	}

	var set = {
	    status: 'loaded',
	    load: function() { return Promise.resolve(faces.slice()); },
	    check: function() { return true; },
	    add: function(f) {
		if (f !== undefined && f !== null && faces.indexOf(f) < 0) {
		    faces.push(f);
		}
		return this;
	    },
	    has: function(f) { return faces.indexOf(f) >= 0; },
	    'delete': function(f) {
		var i = faces.indexOf(f);
		if (i < 0) { return false; }
		faces.splice(i, 1);
		return true;
	    },
	    clear: function() { faces.length = 0; },
	    forEach: function(cb, thisArg) {
		for (var i = 0; i < faces.length; i++) {
		    cb.call(thisArg, faces[i], faces[i], this);
		}
	    },
	    entries: function() { return iterator(true); },
	    keys: function() { return iterator(false); },
	    values: function() { return iterator(false); },
	    addEventListener: function() {},
	    removeEventListener: function() {},
	    dispatchEvent: function() { return true; },
	    onloading: null,
	    onloadingdone: null,
	    onloadingerror: null,
	};

	/* size is live: `add` after a read must be visible. */
	Object.defineProperty(set, 'size', {
	    get: function() { return faces.length; },
	    enumerable: true, configurable: true
	});

	set.ready = Promise.resolve(set);

	/* FontFaceSet is setlike, so for-of over it has to work. */
	set[Symbol.iterator] = function() { return iterator(false); };

	return set;
    },
    /* JSON for a console argument, bounded BEFORE the work rather than
     * after it.
     *
     * The console binding used to call JSON.stringify() and slice the
     * result to 2000 characters. That builds the whole string first, and
     * a page can hand console.* an object with a very large graph behind
     * it: Vue's dev build reports a template warning with
     *
     *     console.warn('[Vue warn]: ' + msg, ...trace)
     *
     * where the trace carries the raw component props. On
     * browserscore.dev those props are the entire feature tree -- every
     * spec, every feature, every score -- reached through reactive
     * proxies, so each property read is a Proxy trap and a dependency
     * registration. Forty-one such warnings cost 177 SECONDS
     * (`JSFUNC CONSOLE.warn calls=41 ms=177010`, 2026-09-05), the JS
     * watchdog interrupted the module mid-render, and the page came out
     * blank -- the console call, not the page, was the whole cost.
     *
     * So emit and count as we go, and stop the walk the moment the budget
     * is gone. The first 2000 characters are the same text the old code
     * kept; they just no longer cost the other several megabytes. */
    consoleJson: function ConsoleJson(value, budget) {
	var BUDGET = (typeof budget === 'number' && budget >= 0) ?
		Math.min(budget, 2000) : 2000;
	/* A cycle is bounded by the budget alone -- every level costs
	 * characters -- but a deep-and-narrow one would still recurse a
	 * few hundred frames, so cap it. */
	var MAXDEPTH = 24;
	var out = [];
	var left = BUDGET;
	var truncated = false;

	/* The caller shares one budget across every argument of the call:
	 * Vue's warning trace carries a dozen of these objects, and the log
	 * line is capped well below a dozen full dumps anyway. */
	if (BUDGET <= 0) {
	    return '[...]';
	}

	function emit(s) {
	    if (left <= 0) {
		truncated = true;
		return false;
	    }
	    if (s.length > left) {
		out.push(s.substring(0, left));
		left = 0;
		truncated = true;
		return false;
	    }
	    out.push(s);
	    left -= s.length;
	    return true;
	}

	function quote(s) {
	    try {
		return JSON.stringify(String(s));
	    } catch (e) {
		return '"[unstringifiable]"';
	    }
	}

	function walk(v, depth) {
	    var t = typeof v;
	    var keys, i, k, sub, first;

	    if (v === null) { return emit('null'); }
	    if (t === 'string') { return emit(quote(v)); }
	    if (t === 'number') {
		return emit(isFinite(v) ? String(v) : 'null');
	    }
	    if (t === 'boolean') { return emit(String(v)); }
	    if (t === 'bigint') { return emit(quote(v)); }
	    /* JSON.stringify drops these from an object and writes null in
	     * an array; the caller only ever sees the object form. */
	    if (t === 'undefined' || t === 'function' || t === 'symbol') {
		return emit('null');
	    }

	    /* Date and anything else that speaks for itself. */
	    try {
		if (typeof v.toJSON === 'function') {
		    return walk(v.toJSON(), depth);
		}
	    } catch (e) { }

	    if (depth >= MAXDEPTH) {
		return emit('"[deep]"');
	    }

	    if (Array.isArray(v)) {
		if (!emit('[')) { return false; }
		for (i = 0; i < v.length; i++) {
		    if (i > 0 && !emit(',')) { return false; }
		    try {
			sub = v[i];
		    } catch (e) {
			sub = null;
		    }
		    if (!walk(sub, depth + 1)) { return false; }
		}
		return emit(']');
	    }

	    try {
		keys = Object.keys(v);
	    } catch (e) {
		return emit('"[opaque]"');
	    }

	    if (!emit('{')) { return false; }
	    first = true;
	    for (i = 0; i < keys.length; i++) {
		k = keys[i];
		/* A getter that throws must not take the log line down. */
		try {
		    sub = v[k];
		} catch (e) {
		    continue;
		}
		if (sub === undefined || typeof sub === 'function' ||
		    typeof sub === 'symbol') {
		    continue;
		}
		if (!first && !emit(',')) { return false; }
		first = false;
		if (!emit(quote(k) + ':')) { return false; }
		if (!walk(sub, depth + 1)) { return false; }
	    }
	    return emit('}');
	}

	walk(value, 0);

	return out.join('') + (truncated ? '...(truncated)' : '');
    }
};

})();

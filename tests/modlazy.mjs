/* Reached only through a dynamic import().  The loader cannot fetch, so this
 * arrives at all only because the scanner recognised the literal specifier in
 * modmain.mjs and prefetched it alongside the static graph.
 */

export const lazy = "lazy-ok";

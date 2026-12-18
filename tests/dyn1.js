/* The dynamically imported chunk.  Its own import is static, and is what the
 * loader has to have been given before this module can be linked -- so it is
 * fetched by the graph walk started for this file, not by the page's. */
import { viaStatic } from './dyn2.js';

export function hello() {
	return 'hello';
}

export const selfUrl = import.meta.url;

export { viaStatic };

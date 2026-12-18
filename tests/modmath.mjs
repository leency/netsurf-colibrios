/* Leaf of the graph: imports nothing, exports every shape. */

export const TAU = 6.283185307179586;

export function add(a, b) {
	return a + b;
}

export default function square(x) {
	return x * x;
}

export const whoami = import.meta.url;

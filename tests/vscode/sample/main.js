// main.js -- something for IntelliSense to chew on.
// Hover a name, press Ctrl+Space, or type `editor.` and wait.

class Editor {
  /** @param {string} name */
  constructor(name) {
    this.name = name;
    this.lines = [];
    this.cursor = { line: 0, column: 0 };
  }

  insert(text) {
    const parts = text.split('\n');
    this.lines.splice(this.cursor.line, 0, ...parts);
    this.cursor.line += parts.length - 1;
    return this;
  }

  get lineCount() {
    return this.lines.length;
  }

  toString() {
    return this.lines.join('\n');
  }
}

const editor = new Editor('monaco');
editor.insert('Visual Studio Code').insert('on ColibriOS');

for (const [i, line] of editor.lines.entries()) {
  console.log(`${i + 1}: ${line}`);
}

export default editor;

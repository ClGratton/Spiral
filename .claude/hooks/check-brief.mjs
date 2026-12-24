// PreToolUse hook on Agent: a brief must quote the project requirements it serves, word for word.
// Reason (2026-12-24): MSAA shipped without the CMAA2 that contract section 8 requires, because the
// coordinator wrote the brief without opening that section and then accepted the result against the brief.
// shortcut: proves the quoted lines exist, not that they are all the relevant ones; the audit step covers that.
import { readFileSync } from "node:fs";
import { join } from "node:path";

const flat = (text) => text.replace(/\s+/g, " ").trim();

export function problem(prompt, read) {
  const start = prompt.search(/^REQUIREMENTS\b/m);
  if (start < 0) return "it has no REQUIREMENTS section";
  const section = prompt.slice(start);
  if (/^REQUIREMENTS: none - \S.{14,}/.test(section)) return null;
  const quotes = [...section.matchAll(/^- ([\w./-]+\.md): "(.{20,})"[ \t]*$/gm)];
  if (!quotes.length) return "its REQUIREMENTS section quotes no document";
  for (const [, file, quote] of quotes) {
    let text;
    try { text = read(file); } catch { return `${file} cannot be read`; }
    if (!flat(text).includes(flat(quote))) return `this is not in ${file}: "${quote.slice(0, 80)}"`;
  }
  return null;
}

if (process.argv[2] === "--self-test") {
  const read = (file) => { if (file !== "Docs/A.md") throw new Error("missing"); return "x\nThe stack is MSAA\n+ CMAA2 final cleanup."; };
  const check = (ok, prompt) => { if ((problem(prompt, read) === null) !== ok) throw new Error(`expected ${ok}: ${prompt}`); };
  check(false, "Add antialiasing.");
  check(false, "REQUIREMENTS\nMSAA, I think.");
  check(false, 'REQUIREMENTS\n- Docs/A.md: "The stack is MSAA and nothing else."');
  check(false, 'REQUIREMENTS\n- Docs/B.md: "The stack is MSAA + CMAA2 final"');
  check(false, "REQUIREMENTS: none - short");
  check(true, 'GOAL\nREQUIREMENTS\n- Docs/A.md: "The stack is MSAA + CMAA2 final cleanup."');
  check(true, "REQUIREMENTS: none - reruns an existing check and reports the counts");
  console.log("check-brief self-test passed");
} else {
  const input = JSON.parse(readFileSync(0, "utf8"));
  const root = process.env.CLAUDE_PROJECT_DIR ?? input.cwd;
  const reason = problem(input.tool_input?.prompt ?? "", (file) => readFileSync(join(root, file), "utf8"));
  if (reason) {
    console.error(`Brief refused: ${reason}. Search the project documents for the topic, read the governing section, and add:\nREQUIREMENTS\n- <document>.md: "<verbatim line>"\nor "REQUIREMENTS: none - <why no project requirement applies>".`);
    process.exit(2);
  }
}

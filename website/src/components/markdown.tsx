import { repo, to } from "@/src/lib/site";

/** The few parts of Markdown the release notes use: headings, paragraphs, lists, tables, quotes, code, pictures, bold and links. */
function inline(text: string): React.ReactNode[] {
  return text.split(/(\*\*.+?\*\*|`[^`]+`|\[[^\]]+\]\([^)]+\)|https?:\/\/[^\s)]+[^\s).,]|#\d+\b)/g).map((t, i) => {
    let m;
    if ((m = /^\*\*(.+)\*\*$/.exec(t))) return <strong key={i}>{inline(m[1])}</strong>;
    if ((m = /^`(.+)`$/.exec(t))) return <code key={i}>{m[1]}</code>;
    if ((m = /^\[(.+)\]\((.+)\)$/.exec(t))) {
      const inside = m[2] === "COMPATIBILITY.md", href = inside ? to("/games/") : /^https?:/.test(m[2]) ? m[2] : `${repo}/blob/master/docs/${m[2]}`;
      return <a key={i} className="text-link" href={href} {...(!inside && { target: "_blank", rel: "noreferrer" })}>{m[1]}</a>;
    }
    if (/^https?:/.test(t)) return <a key={i} className="text-link" href={t} target="_blank" rel="noreferrer">{t.replace(/^https?:\/\//, "")}</a>;
    if (/^#\d+$/.test(t)) return <a key={i} className="text-link" href={`${repo}/issues/${t.slice(1)}`} target="_blank" rel="noreferrer">{t}</a>;
    return t;
  });
}

const start = /^(#{2,4} |- |\d+\. |\||>|```|<)/;
export function Markdown({ text }: { text: string }) {
  const lines = text.split("\n"), out: React.ReactNode[] = [];
  for (let i = 0; i < lines.length;) {
    const l = lines[i], key = i;
    let m;
    if (!l.trim()) { i++; continue; }
    if ((m = /^(#{2,4}) (.*)/.exec(l))) { out.push(m[1].length === 2 ? <h2 key={key}>{inline(m[2])}</h2> : <h3 key={key}>{inline(m[2])}</h3>); i++; continue; }
    if (l.startsWith("```")) { const code = []; for (i++; i < lines.length && !lines[i].startsWith("```"); i++) code.push(lines[i]); i++; out.push(<pre key={key}>{code.join("\n")}</pre>); continue; }
    if (l.startsWith("<")) {
      let block = "";
      for (; i < lines.length && lines[i].trim(); i++) block += lines[i];
      // eslint-disable-next-line @next/next/no-img-element
      for (const p of block.matchAll(/docs\/images\/([\w.-]+)"[^>]*?alt="([^"]*)"/g)) out.push(<img key={key + p[1]} src={to(`/notes/${p[1]}`)} alt={p[2]} loading="lazy" decoding="async" />);
      continue;
    }
    if (l.startsWith("|")) {
      const rows: string[][] = [];
      for (; lines[i]?.startsWith("|"); i++) if (!/^\|[\s:|-]+\|$/.test(lines[i])) rows.push(lines[i].slice(1, -1).split("|").map((c) => c.trim()));
      out.push(<div className="table-scroll" key={key}><table><thead><tr>{rows[0].map((c, n) => <th key={n}>{inline(c)}</th>)}</tr></thead><tbody>{rows.slice(1).map((r, n) => <tr key={n}>{r.map((c, k) => <td key={k}>{inline(c)}</td>)}</tr>)}</tbody></table></div>);
      continue;
    }
    if (/^(- |\d+\. )/.test(l)) {
      const items: string[] = [], List = l.startsWith("- ") ? "ul" : "ol";
      for (; i < lines.length; i++) {
        if (/^(- |\d+\. )/.test(lines[i])) items.push(lines[i].replace(/^(- |\d+\. )/, ""));
        else if (/^\s+\S/.test(lines[i])) items[items.length - 1] += " " + lines[i].trim().replace(/^- /, "• ");
        else break;
      }
      out.push(<List key={key}>{items.map((t, n) => <li key={n}>{inline(t)}</li>)}</List>);
      continue;
    }
    if (l.startsWith(">")) { const q = []; for (; lines[i]?.startsWith(">"); i++) q.push(lines[i].replace(/^>\s?(\[!\w+\])?/, "")); out.push(<blockquote key={key}>{inline(q.join(" "))}</blockquote>); continue; }
    const p = [l];
    for (i++; i < lines.length && lines[i].trim() && !start.test(lines[i]); i++) p.push(lines[i]);
    out.push(<p key={key}>{inline(p.join(" "))}</p>);
  }
  return <>{out}</>;
}

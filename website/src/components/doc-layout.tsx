export function DocHeader({ title, description, aside }: { title: string; description: string; aside?: React.ReactNode }) {
  return <header className="page-header split-header"><div><h1>{title}</h1><p>{description}</p></div>{aside}</header>;
}
export function DocSection({ id, title, children }: { id: string; title: string; children: React.ReactNode }) {
  return <section className="doc-section" id={id}><header><h2>{title}</h2></header><div className="doc-body">{children}</div></section>;
}
export function DocRail({ items }: { items: [string, string][] }) {
  return <aside className="doc-rail"><span>On this page</span>{items.map(([id, label]) => <a href={`#${id}`} key={id}>{label}</a>)}</aside>;
}

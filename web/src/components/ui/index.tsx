import React from 'react'
import type { ReactNode } from 'react'

export type IconName = 'spark' | 'plus' | 'search' | 'refresh' | 'graph' | 'clock' | 'person' | 'close' | 'arrow' | 'source' | 'check' | 'minus'
const paths: Record<IconName, ReactNode> = {
  spark: <path d="m12 3 2.3 6.7L21 12l-6.7 2.3L12 21l-2.3-6.7L3 12l6.7-2.3Z"/>,
  plus: <path d="M12 5v14M5 12h14"/>, search: <><circle cx="10.5" cy="10.5" r="6.5"/><path d="m16 16 4 4"/></>,
  refresh: <><path d="M20 7v5h-5M4 17v-5h5"/><path d="M6.3 7a7 7 0 0 1 11.3-1L20 9M4 15l2.4 3A7 7 0 0 0 18 17"/></>,
  graph: <><circle cx="5" cy="12" r="3"/><circle cx="18" cy="5" r="3"/><circle cx="18" cy="19" r="3"/><path d="m8 10 7-4M8 14l7 4"/></>,
  clock: <><circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/></>,
  person: <><circle cx="12" cy="8" r="4"/><path d="M4 21v-2a8 8 0 0 1 16 0v2"/></>,
  close: <path d="m6 6 12 12M6 18 18 6"/>, arrow: <path d="M5 12h14m-6-6 6 6-6 6"/>,
  source: <><path d="M7 3h9l4 4v14H4V3Zm9 0v5h4M8 12h8M8 16h6"/></>, check: <path d="m5 12 4 4L19 6"/>,minus: <path d="M5 12h14"/>,
}
export function Icon({name}: {name: IconName}) {return <svg className="ui-icon" viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.65" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true">{paths[name]}</svg>}
export function Button({children, icon, variant='secondary', disabled, onClick, title, type='button'}: {children?: ReactNode; icon?: IconName; variant?: 'primary'|'secondary'|'ghost'|'danger'; disabled?: boolean; onClick?: ()=>void; title?: string; type?: 'button'|'submit'}) {return <button className={`ui-button ui-button--${variant}`} type={type} disabled={disabled} onClick={onClick} title={title} aria-label={title}>{icon && <Icon name={icon}/>} {children}</button>}
export function Badge({children, tone='neutral'}: {children: ReactNode; tone?: 'neutral'|'green'|'amber'|'red'}) {return <span className={`ui-badge ui-badge--${tone}`}>{children}</span>}
export function EmptyState({icon='spark', title, description, children}: {icon?: IconName; title: string; description?: string; children?: ReactNode}) {return <div className="ui-empty"><span className="ui-empty__icon"><Icon name={icon}/></span><h3>{title}</h3>{description && <p>{description}</p>}{children}</div>}
export function Modal({title, children, onClose, closeLabel}: {title: string; children: ReactNode; onClose: ()=>void; closeLabel: string}) {
  const ref=React.useRef<HTMLDialogElement>(null)
  React.useEffect(()=>{const d=ref.current; d?.showModal(); return ()=>d?.close()},[])
  return <dialog ref={ref} className="ui-modal" onCancel={onClose}><div className="ui-modal__head"><h2>{title}</h2><Button icon="close" variant="ghost" title={closeLabel} onClick={onClose}/></div>{children}</dialog>
}
export function Field({label, children, hint}: {label: string; children: ReactNode; hint?: string}) {return <label className="ui-field"><span>{label}</span>{children}{hint && <small>{hint}</small>}</label>}
export function TextInput({value,onChange,placeholder,type='text',autoFocus=false}: {value: string; onChange:(v:string)=>void; placeholder?:string; type?:'text'|'date'; autoFocus?:boolean}) {return <input className="ui-input" type={type} value={value} onChange={e=>onChange(e.target.value)} placeholder={placeholder} autoFocus={autoFocus}/>}
export function TextArea({value,onChange,placeholder}: {value:string;onChange:(v:string)=>void;placeholder?:string}) {return <textarea className="ui-input ui-textarea" value={value} onChange={e=>onChange(e.target.value)} placeholder={placeholder}/>}
export function Segments<T extends string>({value,options,onChange}: {value:T;options: readonly {value:T;label:string;icon?:IconName}[];onChange:(v:T)=>void}) {return <div className="ui-segments">{options.map(o=><button type="button" key={o.value} className={value===o.value?'is-active':''} aria-pressed={value===o.value} onClick={()=>onChange(o.value)}>{o.icon && <Icon name={o.icon}/>}<span>{o.label}</span></button>)}</div>}

export function Select({value,onChange,options,label,id}: {value:string;onChange:(value:string)=>void;options:{value:string;label:string}[];label:string;id?:string}) {
  return <select className="ui-input ui-select" id={id} aria-label={label} value={value} onChange={e=>onChange(e.target.value)}>{options.map(o=><option key={o.value} value={o.value}>{o.label}</option>)}</select>
}

import React from 'react'
import type { MemoryGraph as GraphData, GraphNode } from '../../types'
import type { Translate, MessageKey } from '../../i18n'
import { Button, EmptyState } from '../ui'

export function MemoryGraph({data, selected, onSelect, t}: {data: GraphData | null; selected: string | null; onSelect:(node:GraphNode)=>void; t:Translate}) {
  const roles:Record<string,MessageKey>={actor:'actor',subject:'actor',object:'object',sender:'sender',recipient:'recipient',reporter:'reporter',place:'place',time:'time',value:'value',role:'role',argument:'argument',target:'target',evidence:'evidence'}
  const [camera,setCamera]=React.useState({x:0,y:0,zoom:1})
  const drag=React.useRef<{x:number;y:number;cx:number;cy:number}|null>(null)
  React.useEffect(()=>setCamera({x:0,y:0,zoom:1}),[data?.memory_id])
  const layout=React.useMemo(()=>{
    const columns=[data?.nodes.filter(n=>n.kind!=='component' && n.kind!=='evidence')??[], data?.nodes.filter(n=>n.kind==='component')??[],data?.nodes.filter(n=>n.kind==='evidence')??[]]
    const height=Math.max(620,...columns.map(c=>c.length*86+100))
    const positions=new Map<string,{x:number;y:number}>()
    columns.forEach((col,i)=>col.forEach((node,j)=>positions.set(node.id,{x:145+i*355,y:height/2+(j-(col.length-1)/2)*86})))
    return {height,positions}
  },[data])
  if(!data || !data.nodes.length)return <EmptyState icon="graph" title={t('noSelection')} description={t('selectNode')}/>
  return <section className="memory-graph" aria-label={t('graph')}>
    <p className="memory-hint memory-graph__note">{t('extractionNote')}</p><div className="memory-graph__legend">{(['person','component','evidence'] as const).map(kind=><span key={kind}><i className={`graph-dot graph-dot--${kind}`}/>{t(kind)}</span>)}</div>
    <svg className="memory-graph__canvas" viewBox={`0 0 1000 ${layout.height}`} role="group" aria-label={t('graph')}
      onPointerDown={e=>{if(e.target===e.currentTarget){e.currentTarget.setPointerCapture(e.pointerId);drag.current={x:e.clientX,y:e.clientY,cx:camera.x,cy:camera.y}}}}
      onPointerMove={e=>{if(drag.current)setCamera(c=>({...c,x:drag.current!.cx+(e.clientX-drag.current!.x)*1000/e.currentTarget.clientWidth,y:drag.current!.cy+(e.clientY-drag.current!.y)*layout.height/e.currentTarget.clientHeight}))}}
      onPointerUp={()=>drag.current=null} onPointerCancel={()=>drag.current=null}>
      <defs><pattern id="memory-grid" width="24" height="24" patternUnits="userSpaceOnUse"><circle cx="1" cy="1" r="1" className="memory-graph__grid"/></pattern><marker id="graph-arrow" viewBox="0 0 10 10" refX="8" refY="5" markerWidth="5" markerHeight="5" orient="auto-start-reverse"><path d="M0 0 10 5 0 10z"/></marker></defs>
      <rect width="1000" height={layout.height} fill="url(#memory-grid)" pointerEvents="none"/>
      <g transform={`translate(${camera.x} ${camera.y}) translate(500 ${layout.height/2}) scale(${camera.zoom}) translate(-500 ${-layout.height/2})`}>
        {data.edges.map(edge=>{const a=layout.positions.get(edge.source),b=layout.positions.get(edge.target);if(!a||!b)return null;return <g key={edge.id} className="graph-edge"><path d={`M${a.x+(b.x>=a.x?94:-94)},${a.y} C${(a.x+b.x)/2},${a.y} ${(a.x+b.x)/2},${b.y} ${b.x+(b.x>=a.x?-95:95)},${b.y}`} markerEnd="url(#graph-arrow)"/><text x={(a.x+b.x)/2} y={(a.y+b.y)/2-7} textAnchor="middle">{roles[edge.label]?t(roles[edge.label]):edge.label}</text></g>})}
        {data.nodes.map(node=>{const p=layout.positions.get(node.id)!;return <g key={node.id} className={`graph-node graph-node--${node.kind}${selected===node.id?' is-selected':''}`} transform={`translate(${p.x} ${p.y})`} role="button" tabIndex={0} aria-label={node.label} onClick={()=>onSelect(node)} onKeyDown={e=>{if(e.key==='Enter'||e.key===' '){e.preventDefault();onSelect(node)}}}>
          <title>{node.label}</title><rect x="-94" y="-29" width="188" height="58" rx="14"/>
          <circle cx="-76" cy="-7" r="3.5"/><text x="-65" y="-3" className="graph-node__kind">{t(node.kind)}</text>
          <foreignObject x="-76" y="3" width="155" height="21"><div className="graph-node__label">{node.label}</div></foreignObject>
        </g>})}
      </g>
    </svg>
    <div className="memory-graph__tools"><Button icon="minus" title={t('zoomOut')} onClick={()=>setCamera(c=>({...c,zoom:Math.max(.4,c.zoom-.15)}))}/><Button icon="plus" title={t('zoomIn')} onClick={()=>setCamera(c=>({...c,zoom:Math.min(2,c.zoom+.15)}))}/><Button icon="refresh" title={t('resetView')} onClick={()=>setCamera({x:0,y:0,zoom:1})}/></div>
  </section>
}

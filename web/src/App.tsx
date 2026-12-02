import React from 'react'
import { api, ApiError } from './api'
import { translator } from './i18n'
import type { MessageKey } from './i18n'
import type { Locale, View, Store, Page, MemorySummary, MemoryDetail, MemoryGraph as GraphData, GraphNode, Job, RuntimeStatus, SearchResult, TimelineEntry, Personality, Biography, ToastMessage } from './types'
import { Badge, Button, EmptyState, Field, Icon, Modal, Segments, TextArea, TextInput, Select } from './components/ui'
import { MemoryGraph } from './components/memory/MemoryGraph'
import { Inspector, JobList, Timeline, PersonalityPanel, BiographyPanel } from './components/memory/Panels'

export function App() {
  const [locale,setLocale]=React.useState<Locale>('zh-CN')
  const t=React.useMemo(()=>translator(locale),[locale])
  const [stores,setStores]=React.useState<Page<Store>|null>(null)
  const [owner,setOwner]=React.useState<Store|null>(null)
  const [memories,setMemories]=React.useState<Page<MemorySummary>|null>(null)
  const [snapshot,setSnapshot]=React.useState<number|undefined>()
  const [biography,setBiography]=React.useState<Biography|null>(null)
  const [age,setAge]=React.useState('')
  const [ageDate,setAgeDate]=React.useState('')
  const [retireReason,setRetireReason]=React.useState('')
  const [retireTarget,setRetireTarget]=React.useState<string|null>(null)
  const [sourceMaterial,setSourceMaterial]=React.useState<{text:string;sha256:string}|null>(null)
  const [jobDetail,setJobDetail]=React.useState<Job|null>(null)
  const [jobOffset,setJobOffset]=React.useState(0)
  const [jobPage,setJobPage]=React.useState<Page<Job>|null>(null)
  const [memoryId,setMemoryId]=React.useState<string|null>(null)
  const [detail,setDetail]=React.useState<MemoryDetail|null>(null)
  const [graph,setGraph]=React.useState<GraphData|null>(null)
  const [selected,setSelected]=React.useState<GraphNode|null>(null)
  const [jobs,setJobs]=React.useState<Job[]>([])
  const [models,setModels]=React.useState<RuntimeStatus|null>(null)
  const [view,setView]=React.useState<View>('graph')
  const [timeline,setTimeline]=React.useState<Page<TimelineEntry>|null>(null)
  const [personality,setPersonality]=React.useState<Personality|null>(null)
  const [query,setQuery]=React.useState('')
  const [results,setResults]=React.useState<SearchResult[]|null>(null)
  const [busy,setBusy]=React.useState(false)
  const [dialog,setDialog]=React.useState<'library'|'ingest'|'age'|'retire'|null>(null)
  const [name,setName]=React.useState('')
  const [input,setInput]=React.useState('')
  const [authorMode,setAuthorMode]=React.useState<'self'|'other'>('self')
  const [authorName,setAuthorName]=React.useState('')
  const [sourceDate,setSourceDate]=React.useState('')
  const [toasts,setToasts]=React.useState<ToastMessage[]>([])
  const currentOwner=React.useRef(owner?.owner_id)
  currentOwner.current=owner?.owner_id
  const requestVersion=React.useRef(0)
  const notifiedJobs=React.useRef(new Set<string>())
  const [refreshKey,setRefreshKey]=React.useState(0)
  const notify=React.useCallback((message:string,tone:ToastMessage['tone']='error')=>setToasts(old=>[...old.slice(-3),{id:Date.now()+Math.random(),message,tone}]),[])
  const failure=React.useCallback((error:unknown)=>{
    const code=error instanceof ApiError?error.code:'request_failed'
    const key: MessageKey=code==='network_error'?'networkError':code.includes('model')?'modelFailed':code.includes('evidence')?'evidenceInvalid':code.includes('invalid')||code.includes('required')?'invalidInput':'requestFailed'
    notify(`${t(key)} · ${code}`)
  },[notify,t])
  const loadStores=React.useCallback(async(offset=0)=>{try{const page=await api.stores(offset);setStores(page);setOwner(old=>old??page.items[0]??null)}catch(e){failure(e)}},[failure])
  const loadMemories=React.useCallback(async(offset=0)=>{if(!owner)return;try{const page=await api.memories(owner.owner_id,offset);if(currentOwner.current!==owner.owner_id)return;setMemories(page);setMemoryId(old=>old??page.items[0]?.memory_id??null)}catch(e){failure(e)}},[owner,failure])
  const loadTimeline=React.useCallback(async(offset=0)=>{if(!owner)return;try{const page=await api.timeline(owner.owner_id,offset);if(currentOwner.current===owner.owner_id)setTimeline(page)}catch(e){failure(e)}},[owner,failure])
  React.useEffect(()=>{void loadStores();api.models().then(setModels).catch(failure)},[loadStores,failure])
  React.useEffect(()=>{++requestVersion.current;setSnapshot(undefined);setBiography(null);setSourceMaterial(null);setJobDetail(null);setJobOffset(0);setMemoryId(null);setMemories(null);setDetail(null);setGraph(null);setSelected(null);setResults(null);setTimeline(null);setPersonality(null);notifiedJobs.current.clear();void loadMemories()},[owner?.owner_id])
  React.useEffect(()=>{if(refreshKey)void loadMemories(memories?.offset??0)},[refreshKey])
  React.useEffect(()=>{
    const version=++requestVersion.current
    if(!owner||!memoryId)return
    setDetail(null);setGraph(null)
    Promise.all([api.memory(owner.owner_id,memoryId,snapshot),api.graph(owner.owner_id,memoryId,snapshot)]).then(([d,g])=>{if(version===requestVersion.current){setDetail(d);setGraph(g);setSelected(null)}}).catch(e=>{if(version===requestVersion.current)failure(e)})
  },[owner?.owner_id,memoryId,snapshot,refreshKey,failure])
  React.useEffect(()=>{
    if(!owner)return
    let active=true
    let timer:ReturnType<typeof setTimeout>|undefined
    const poll=async()=>{
      try {
        const page=await api.jobs(owner.owner_id,jobOffset)
        if(!active)return
        setJobs(page.items);setJobPage(page)
        setJobDetail(old=>old?page.items.find(j=>j.job_id===old.job_id)??old:null)
        let changed=false
        for(const job of page.items){
          const key=`${job.job_id}:${job.status}`
          if((job.status==='completed'||job.status==='partial'||job.status==='failed')&&!notifiedJobs.current.has(key)){
            notifiedJobs.current.add(key)
            if(job.status==='failed')notify(`${t('failed')} · ${job.error_code??'request_failed'}`)
            else {changed=true;if(job.status==='partial')notify(t('partial'),'warning')}
          }
        }
        if(changed)setRefreshKey(k=>k+1)
        timer=setTimeout(poll,4000)
      } catch(e) {if(active)failure(e)}
    }
    void poll()
    return()=>{active=false;if(timer)clearTimeout(timer)}
  },[owner?.owner_id,jobOffset,refreshKey,failure,notify,t])
  React.useEffect(()=>{
    if(!owner)return
    if(view==='timeline'){void loadTimeline();api.biography(owner.owner_id).then(data=>{if(currentOwner.current===owner.owner_id)setBiography(data)}).catch(failure)}
    if(view==='personality')api.personality(owner.owner_id).then(data=>{if(currentOwner.current===owner.owner_id)setPersonality(data)}).catch(failure)
  },[view,owner?.owner_id,refreshKey,loadTimeline,failure])
  const chooseStore=(store:Store)=>{currentOwner.current=store.owner_id;++requestVersion.current;setOwner(store);setView('graph');setJobs([])}
  const openMemory=(id:string,at?:number)=>{setSnapshot(at);setMemoryId(id);setView('graph');setResults(null)}
  const createLibrary=async()=>{
    if(!name.trim()){notify(t('emptyName'),'warning');return}
    setBusy(true)
    try {const created=await api.createStore(name.trim());setOwner({...created,display_name:name.trim()});setDialog(null);setName('');await loadStores()}catch(e){failure(e)}finally{setBusy(false)}
  }
  const ingest=async()=>{
    if(!owner)return
    if(!input.trim()){notify(t('emptyText'),'warning');return}
    if(authorMode==='other'&&!authorName.trim()){notify(t('emptyAuthor'),'warning');return}
    setBusy(true)
    try{await api.ingest(owner.owner_id,input,authorMode==='self'?'@self':authorName.trim(),sourceDate||null);setDialog(null);setInput('');setRefreshKey(k=>k+1);notify(t('processingSubmitted'),'info')}catch(e){failure(e)}finally{setBusy(false)}
  }
  const search=async()=>{if(!owner||!query.trim())return;setBusy(true);try{const page=await api.search(owner.owner_id,query);if(currentOwner.current===owner.owner_id)setResults(page.items)}catch(e){failure(e)}finally{setBusy(false)}}
  const reflect=async()=>{if(!owner)return;setBusy(true);try{await api.reflect(owner.owner_id);setRefreshKey(k=>k+1);notify(t('processingSubmitted'),'info')}catch(e){failure(e)}finally{setBusy(false)}}
  const saveAge=async()=>{if(!owner)return;if(!/^\d+$/.test(age)||!ageDate){notify(t('invalidInput'),'warning');return}setBusy(true);try{const data=await api.ageClaim(owner.owner_id,Number(age),ageDate);if(currentOwner.current===owner.owner_id){setBiography(data);setDialog(null);setRefreshKey(k=>k+1)}}catch(e){failure(e)}finally{setBusy(false)}}
  const retire=async()=>{if(!owner||!retireTarget||!retireReason.trim()){notify(t('invalidInput'),'warning');return}setBusy(true);try{await api.retire(owner.owner_id,retireTarget,retireReason.trim());if(currentOwner.current===owner.owner_id){setDialog(null);setRetireTarget(null);setRetireReason('');setMemoryId(null);setDetail(null);setGraph(null);setRefreshKey(k=>k+1)}}catch(e){failure(e)}finally{setBusy(false)}}
  return <div className="memory-app">
    <aside className="memory-app__sidebar">
      <div className="memory-app__brand"><span><Icon name="spark"/></span><div><h1>{t('app')}</h1><p>{t('tagline')}</p></div></div>
      <section><div className="memory-sidebar-section__head"><h2>{t('library')}</h2><Button icon="plus" variant="ghost" title={t('newLibrary')} onClick={()=>setDialog('library')}/></div>
        {stores?.items.map(store=><button type="button" className={`memory-store${owner?.owner_id===store.owner_id?' is-active':''}`} key={store.owner_id} onClick={()=>chooseStore(store)}><Icon name="person"/><span>{store.display_name??store.external_key}</span></button>)}
        {stores && stores.total>stores.limit && <div className="memory-pagination"><Button disabled={stores.offset===0} onClick={()=>void loadStores(Math.max(0,stores.offset-stores.limit))}>{t('previous')}</Button><Button disabled={!stores.has_more} onClick={()=>void loadStores(stores.offset+stores.limit)}>{t('more')}</Button></div>}
      </section>
      <div className="memory-model-status"><span>{models?.extraction.configured?t('modelReady'):models?t('modelUnavailable'):t('loading')}</span>{models?.extraction.configured&&<Badge tone="green">{models.extraction.name}</Badge>}</div>
      <JobList jobs={jobs} t={t} onOpen={setJobDetail}/>{jobPage&&jobPage.total>5&&<div className="memory-pagination"><Button disabled={jobOffset===0} onClick={()=>setJobOffset(Math.max(0,jobOffset-5))}>{t('previous')}</Button><Button disabled={!jobPage.has_more} onClick={()=>setJobOffset(jobOffset+5)}>{t('more')}</Button></div>}
      <div className="memory-sidebar-footer"><span>{t('language')}</span><Select label={t('language')} value={locale} onChange={v=>setLocale(v as Locale)} options={[{value:'zh-CN',label:'中文'},{value:'en',label:'English'}]}/></div>
    </aside>
    <main className="memory-app__main">
      <header className="memory-app__header"><div><h2>{owner?.display_name??owner?.external_key??t('library')}</h2><p>{owner?`${t('total')} ${memories?.total??0} ${t('items')}`:t('begin')}</p></div><div className="memory-app__actions"><Button icon="refresh" title={t('refresh')} onClick={()=>{void loadStores();setRefreshKey(k=>k+1)}}/><Button icon="plus" variant="primary" disabled={!owner} onClick={()=>setDialog('ingest')}>{t('ingest')}</Button></div></header>
      {!owner ? <EmptyState title={t('emptyLibrary')} description={t('begin')}><Button icon="plus" variant="primary" onClick={()=>setDialog('library')}>{t('newLibrary')}</Button></EmptyState> : <>
        <div className="memory-toolbar"><Segments<View> value={view} options={[{value:'graph',label:t('graph'),icon:'graph'},{value:'timeline',label:t('timeline'),icon:'clock'},{value:'personality',label:t('personality'),icon:'person'}]} onChange={v=>{setView(v);setResults(null)}}/><form className="memory-search" onSubmit={e=>{e.preventDefault();void search()}}><TextInput value={query} onChange={setQuery} placeholder={t('searchPlaceholder')}/><Button type="submit" icon="search" title={t('search')} disabled={busy||!query.trim()}/></form></div>
        {results!==null ? <section><div className="memory-section-heading"><h2>{t('searchResults')}</h2><Button variant="ghost" onClick={()=>setResults(null)}>{t('back')}</Button></div>{results.length?<div className="memory-search-results">{results.map(r=><article key={r.component_id}><Badge>{t('score')} {r.similarity.toFixed(3)}</Badge>{r.modality&&<Badge>{t(r.modality)}</Badge>}<p>{r.text}</p><blockquote>{r.evidence}</blockquote><Button variant="ghost" icon="arrow" onClick={()=>openMemory(r.memory_id)}>{t('openMemory')}</Button></article>)}</div>:<EmptyState icon="search" title={t('noResults')}/>}</section> : view==='graph' ? <div className="memory-workspace"><div className="memory-workspace__center"><div className="memory-memory-nav"><label htmlFor="memory-select">{t('selectedMemory')}</label><Select id="memory-select" label={t('selectedMemory')} value={memoryId??''} onChange={v=>{setSnapshot(undefined);setMemoryId(v)}} options={[(memoryId&&!memories?.items.some(m=>m.memory_id===memoryId)?{value:memoryId,label:detail?.components.find(c=>c.rule)?.rule??memoryId}:null),...(memories?.items??[]).map(m=>({value:m.memory_id,label:m.label??m.source_excerpt??m.memory_id}))].filter((v):v is {value:string;label:string}=>v!==null)}/>{snapshot&&<Badge>{t('snapshotNote')}</Badge>}<Button variant="ghost" title={t('previous')} disabled={!memories||memories.offset===0} onClick={()=>{setMemoryId(null);void loadMemories(Math.max(0,(memories?.offset??0)-20))}}>{t('previous')}</Button><Button variant="ghost" title={t('more')} disabled={!memories?.has_more} onClick={()=>{setMemoryId(null);void loadMemories((memories?.offset??0)+20)}}>{t('more')}</Button></div>{memories?.total===0?<EmptyState title={t('emptyMemories')} description={t('begin')}/>:<MemoryGraph data={graph} selected={selected?.id??null} onSelect={setSelected} t={t}/>}</div><Inspector node={selected} detail={detail} t={t} onRetire={!snapshot&&detail?()=>{setRetireTarget(detail.memory_id);setRetireReason('');setDialog('retire')}:undefined} onSource={id=>{void api.material(owner.owner_id,id).then(data=>{if(currentOwner.current===owner.owner_id)setSourceMaterial(data)}).catch(failure)}} onUse={c=>{void api.use(owner.owner_id,c.component_id,c.component_revision).then(()=>{notify(t('useRecorded'),'info');setRefreshKey(k=>k+1)}).catch(failure)}}/></div> : view==='timeline' ? <><BiographyPanel data={biography} onAdd={()=>setDialog('age')} t={t}/><Timeline page={timeline} onOpen={openMemory} onPage={offset=>void loadTimeline(offset)} t={t}/></> : <PersonalityPanel data={personality} onGenerate={()=>void reflect()} onOpen={openMemory} busy={busy} t={t}/>}
      </>}
    </main>
    {dialog==='library'&&<Modal title={t('newLibrary')} onClose={()=>setDialog(null)} closeLabel={t('close')}><Field label={t('libraryName')}><TextInput value={name} onChange={setName} autoFocus/></Field><div className="memory-dialog-actions"><Button onClick={()=>setDialog(null)}>{t('cancel')}</Button><Button variant="primary" disabled={busy} onClick={()=>void createLibrary()}>{t('create')}</Button></div></Modal>}
    {dialog==='ingest'&&<Modal title={t('ingest')} onClose={()=>setDialog(null)} closeLabel={t('close')}><Field label={t('inputText')} hint={t('inputScope')}><TextArea value={input} onChange={setInput} placeholder={t('inputPlaceholder')}/></Field><Field label={t('author')}><Segments<'self'|'other'> value={authorMode} options={[{value:'self',label:t('selfAuthor')},{value:'other',label:t('otherAuthor')}]} onChange={setAuthorMode}/></Field>{authorMode==='other'&&<Field label={t('authorName')}><TextInput value={authorName} onChange={setAuthorName}/></Field>}<Field label={t('sourceDate')}><TextInput value={sourceDate} onChange={setSourceDate} type="date"/></Field><div className="memory-dialog-actions"><Button onClick={()=>setDialog(null)}>{t('cancel')}</Button><Button icon="spark" variant="primary" disabled={busy} onClick={()=>void ingest()}>{t('submit')}</Button></div></Modal>}
    {dialog==='retire'&&<Modal title={t('retireMemory')} closeLabel={t('close')} onClose={()=>setDialog(null)}><p className="memory-hint">{t('retireNote')}</p><Field label={t('retireReason')}><TextInput value={retireReason} onChange={setRetireReason}/></Field><div className="memory-dialog-actions"><Button onClick={()=>setDialog(null)}>{t('cancel')}</Button><Button variant="danger" disabled={busy||!retireReason.trim()} onClick={()=>void retire()}>{t('retireConfirm')}</Button></div></Modal>}
    {dialog==='age'&&<Modal title={t('addAge')} closeLabel={t('close')} onClose={()=>setDialog(null)}><Field label={t('age')}><TextInput value={age} onChange={setAge}/></Field><Field label={t('asOf')}><TextInput type="date" value={ageDate} onChange={setAgeDate}/></Field><div className="memory-dialog-actions"><Button disabled={busy} variant="primary" onClick={()=>void saveAge()}>{t('save')}</Button></div></Modal>}
    {sourceMaterial&&<Modal title={t('inputText')} closeLabel={t('close')} onClose={()=>setSourceMaterial(null)}><pre className="memory-source-text">{sourceMaterial.text}</pre><code className="memory-reference">SHA256 {sourceMaterial.sha256}</code></Modal>}
    {jobDetail&&<Modal title={t('jobDetail')} closeLabel={t('close')} onClose={()=>setJobDetail(null)}><Badge>{t(jobDetail.status)}</Badge><p>{t('phase')}: {t((['queued','preparing','identifying','structuring','verifying','embedding','reflecting','done','failed'].includes(jobDetail.phase)?jobDetail.phase:'unknown') as MessageKey)} · {jobDetail.done_count}/{jobDetail.total_count}</p>{jobDetail.error_code&&<p className="memory-hint">{jobDetail.error_code}: {jobDetail.error_detail}</p>}{jobDetail.result?.memory_ids?.map(id=><Button key={id} icon="arrow" onClick={()=>{openMemory(id);setJobDetail(null)}}>{t('openMemory')}</Button>)}{jobDetail.result?.unresolved?.length?<section><h3>{t('unresolved')}</h3>{jobDetail.result.unresolved.map((u,i)=><article key={i}><p>{u.text??u.statement}</p><code className="memory-reference">{u.reason}</code></article>)}</section>:null}</Modal>}
    <div className="memory-toast-stack" role="region" aria-live="polite">{toasts.map(toast=><div className={`memory-toast memory-toast--${toast.tone}`} key={toast.id}><span>{toast.message}</span><Button variant="ghost" icon="close" title={t('close')} onClick={()=>setToasts(items=>items.filter(v=>v.id!==toast.id))}/></div>)}</div>
  </div>
}

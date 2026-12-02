import type { Store, Page, MemorySummary, MemoryDetail, MemoryGraph, Job, RuntimeStatus, SearchResult, TimelineEntry, Personality, Biography } from './types'

export class ApiError extends Error { constructor(readonly code: string, readonly detail?: string) { super(code) } }
async function request<T>(path: string, init?: RequestInit): Promise<T> {
  let response: Response
  try { response = await fetch(path, init) } catch { throw new ApiError('network_error') }
  const value = await response.json()
  if (!response.ok) throw new ApiError(value.code ?? 'request_failed', value.detail)
  return value as T
}
const post = <T>(path: string, value: unknown) => request<T>(path, {method: 'POST', headers: {'Content-Type': 'application/json'}, body: JSON.stringify(value)})
const base = (owner: string) => `/v1/stores/${encodeURIComponent(owner)}`
export const api = {
  stores: (offset=0) => request<Page<Store>>(`/v1/stores?offset=${offset}&limit=20`),
  createStore: (name: string) => post<Store>('/v1/stores', {external_key: crypto.randomUUID(), display_name: name}),
  memories: (owner: string, offset=0) => request<Page<MemorySummary>>(`${base(owner)}/memories?offset=${offset}&limit=20`),
  memory: (owner: string, memory: string, snapshot?: number) => request<MemoryDetail>(`${base(owner)}/memories/${encodeURIComponent(memory)}${snapshot?`?snapshot=${snapshot}`:''}`),
  material: (owner:string,id:string) => request<{text:string;sha256:string}>(`${base(owner)}/materials/${encodeURIComponent(id)}`),
  graph: (owner: string, memory: string, snapshot?:number) => request<MemoryGraph>(`${base(owner)}/graph?memory_id=${encodeURIComponent(memory)}${snapshot?`&snapshot=${snapshot}`:''}`),
  jobs: (owner: string, offset=0) => request<Page<Job>>(`${base(owner)}/jobs?limit=5&offset=${offset}`),
  job: (owner:string,id:string) => request<Job>(`${base(owner)}/jobs/${encodeURIComponent(id)}`),
  biography: (owner:string) => request<Biography>(`${base(owner)}/biography`),
  ageClaim: (owner:string, age:number, asOf:string) => post<Biography>(`${base(owner)}/age-claims`,{operation_key:crypto.randomUUID(),age_years:age,as_of:asOf,age_basis:'completed_years'}),
  models: () => request<RuntimeStatus>('/v1/models'),
  ingest: (owner: string, text: string, author: string, authoredOn: string | null) => post<Job>(`${base(owner)}/ingest`, {text, source_author: author, authored_on: authoredOn, operation_key: crypto.randomUUID()}),
  search: (owner: string, query: string) => post<{items: SearchResult[]}>(`${base(owner)}/search`, {query, limit: 12}),
  retire: (owner:string,id:string,reason:string) => post<{last_active_snapshot:number}>(`${base(owner)}/memories/${encodeURIComponent(id)}/retire`,{operation_key:crypto.randomUUID(),reason}),
  use: (owner: string, component: string, revision: number) => post<{strength_status: string}>(`${base(owner)}/uses`, {operation_key: crypto.randomUUID(), namespace: 'web', event_key: crypto.randomUUID(), components: [{component_id: component, component_revision: revision}]}),
  timeline: (owner: string, offset=0) => request<Page<TimelineEntry>>(`${base(owner)}/timeline?offset=${offset}&limit=30`),
  personality: (owner: string) => request<Personality>(`${base(owner)}/personality`),
  reflect: (owner: string) => post<Job>(`${base(owner)}/reflect`, {operation_key: crypto.randomUUID()}),
}

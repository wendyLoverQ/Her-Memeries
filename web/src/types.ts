export type Locale = 'zh-CN' | 'en'
export type View = 'graph' | 'timeline' | 'personality'
export interface Store { owner_id: string; external_key: string; display_name?: string | null; self_entity_id: string; change_seq: number }
export interface Page<T> { items: T[]; total: number; offset: number; limit: number; has_more: boolean; snapshot?: number }
export interface MemorySummary { memory_id: string; created_seq: number; label?: string; component_count?: number; source_excerpt?: string; event_time?: string | null }
export interface Evidence { evidence_id: string; acquisition_id: string; material_id: string; byte_start: number; byte_end: number; quote: string }
export interface MemoryTarget { slot: string; role?: string; kind: string; entity_id?: string; component_id?: string; component_revision?: number; text?: string; decimal?: string; boolean?: boolean }
export interface MemoryComponent { component_id: string; component_revision: number; binding_id: string; kind: string; rule?: string; remembered_label?: string | null; entity_id?: string; negated?: boolean; modality?: string | null; targets: MemoryTarget[]; evidence: Evidence[]; use_count: number; strength_status: string; computed_states: {calculation_version: string; value: number; state_version: number}[] }
export interface MemoryDetail { owner_id: string; memory_id: string; snapshot: number; components: MemoryComponent[] }
export type GraphKind = 'person' | 'object' | 'place' | 'concept' | 'component' | 'evidence'
export interface GraphNode { id: string; kind: GraphKind; label: string; component_id?: string; component_revision?: number; evidence?: string; subtitle?: string }
export interface GraphEdge { id: string; source: string; target: string; label: string }
export interface MemoryGraph { nodes: GraphNode[]; edges: GraphEdge[]; memory_id: string; snapshot: number }
export interface Job { job_id: string; source_actor_entity_id?:string|null; kind: string; status: 'queued' | 'running' | 'completed' | 'partial' | 'failed' | 'cancelled'; phase: string; created_at: number; memory_id?: string | null; error_code?: string | null; error_detail?: string | null; done_count: number; total_count: number; result?: {memory_ids?: string[]; unresolved?: {reason: string; text?: string; statement?: string}[]; reason?: string} }
export interface ModelStatus { configured: boolean; name: string; state: string }
export interface RuntimeStatus { embedding: ModelStatus; extraction: ModelStatus }
export interface SearchResult { memory_id: string; component_id: string; component_revision: number; text: string; similarity: number; modality: 'asserted'|'reported'|'planned'|'imagined'|'conditional'|'undetermined'|null;negated:boolean;rule:string; evidence: string; source?: string }
export interface TimelineEntry { memory_id: string; label: string; event_date: string | null; date_precision: string | null; stage: 'childhood' | 'adolescence' | 'adulthood' | 'mixed' | 'unknown'; age_min?: number | null; age_max?: number | null; date_basis?: string; date_assumptions?:string[]; evidence: string }
export interface SourceRef { memory_id: string; component_id: string; component_revision: number }
export interface Biography { status: string; birth_earliest: string|null; birth_latest: string|null; assumptions: {code:string}[]; claims: {claim_id:string; age_years?:number; reference_date?:string; calculation_status?:string}[]; stage_windows: {stage: 'childhood'|'adolescence'|'adulthood';start_earliest:string;start_latest:string;end_earliest:string|null;end_latest:string|null}[] }
export interface PersonalityClaim { claim_id: string; title: string; statement: string; status: 'supported' | 'hypothesis'; evidence_ids: string[]; evidence: SourceRef[] }
export interface Personality { revision: number; generated_at?: number; model?: string; snapshot?: number; claims: PersonalityClaim[]; core_memories: {memory_id: string; title: string; reason: string; event_quote: string; meaning_quote: string; evidence:SourceRef[]}[]; status: string }
export interface ToastMessage { id: number; tone: 'error' | 'warning' | 'info'; message: string }

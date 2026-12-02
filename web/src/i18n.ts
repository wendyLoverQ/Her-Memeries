import type { Locale } from './types'

const zh = {
  asserted:'陈述', reported:'转述', planned:'计划', imagined:'梦境／想象', conditional:'条件', undetermined:'性质未定', modality:'表达性质', negated:'关系否定', yes:'是', no:'否', action:'行动', state:'属性状态', actor:'主体', recipient:'接收者', sender:'给出者', reporter:'转述者', value:'取值', time:'时间', role:'角色', argument:'参数', target:'目标', extractionNote:'可对照原文核查关系；发现错误可标记无效。',
  retireMemory:'标记这条记忆有误', retireReason:'原因', retireNote:'标记后退出当前检索，原文和历史仍保留；可重新输入更正后的材料。', retireConfirm:'确认标记无效', verifying:'核对原文语义',
  preparing:'准备原文', identifying:'识别完整表达', structuring:'核对人物与内容', embedding:'建立检索表示', reflecting:'核对自我认识', done:'处理结束', partial:'部分完成', mixed:'跨阶段', biography:'年龄依据', age:'周岁', asOf:'报告年龄的日期', addAge:'登记年龄',
  conflict:'年龄依据存在冲突', estimated:'已推算范围', birthUnknown:'出生范围未知', ageAssumption:'含有未说明口径的年龄，推算暂按周岁解释',
  stageStart:'起始范围', stageEnd:'结束范围', openEnded:'至今后', jobDetail:'处理详情', unresolved:'未解析内容',
  inspectJob:'查看处理结果', phase:'当前步骤', inputJob:'原文提取', reflectJob:'人格整理', stale:'来源已经变化，请重新整理',
  rangeNote:'根据年龄和参照日期推算；边界不确定时保留范围。', snapshotNote:'正在查看被引用的历史版本',
  usedRanking:'确认使用会参与下一次召回排序，不改变原文内容。',

  app: 'Her Memories', tagline: '记忆 · 关系 · 成长', library: '记忆库', newLibrary: '新建记忆库', libraryName: '记忆库名称', create: '创建', cancel: '取消', save: '保存',
  graph: '记忆图谱', timeline: '生命时间线', personality: '人格线索', memories: '记忆', sources: '原文依据', ingest: '写入记忆', search: '搜索记忆', searchPlaceholder: '她记得什么？',
  refresh: '刷新', more: '下一页', previous: '上一页', emptyLibrary: '还没有记忆库', emptyMemories: '这座记忆库还没有内容', begin: '从一段真实经历开始',
  noSelection: '选择一条记忆，查看它的关系与来源', detail: '成分详情', reference: '内容引用', kind: '类型', relation: '关系', version: '版本', uses: '已使用',
  noEvidence: '这项内容尚未关联原文依据', noStrength: '尚未计算提取强度', selectNode: '选择节点查看详情', source: '来源', inputText: '原文', inputPlaceholder: '记录一次经历、一段对话，或一项明确的认识……',
  author: '原文陈述者', selfAuthor: '记忆主体本人', otherAuthor: '其他人', authorName: '陈述者称呼', sourceDate: '原文日期（未知可留空）', submit: '解析并保存',
  jobs: '处理记录', queued: '等待处理', running: '处理中', completed: '已完成', failed: '处理失败', cancelled: '已取消', noJobs: '暂无处理任务',
  loading: '正在读取', modelReady: '本地模型', modelUnavailable: '模型未配置', unknownTime: '时间未明', childhood: '童年', adolescence: '青少年', adulthood: '成年', unknown: '未确定',
  noTimeline: '还没有可展示的时间记录', noPersonality: '尚未形成人格线索', generatePersonality: '整理人格线索', hypotheses: '模型推断', supported: '有明确依据',
  coreMemories: '核心记忆候选', evidenceCount: '条依据', zoomIn: '放大', zoomOut: '缩小', resetView: '重置视图', markUsed: '登记本次使用', useRecorded: '已登记使用，并参与后续召回排序',
  person: '人物', object: '对象', place: '地点', concept: '概念', component: '记忆成分', evidence: '依据', searchResults: '检索结果', noResults: '没有找到可用的记忆',
  score: '语义相似度', openMemory: '打开记忆', close: '关闭', total: '共', items: '条', stagePolicy: '阶段为显示分组；不表示人格由该年龄决定',
  inferenceNote: '人格线索是有来源的模型整理，不是心理诊断。', networkError: '无法连接记忆服务', requestFailed: '请求未完成', invalidInput: '请检查输入内容',
  modelFailed: '本地模型调用失败', evidenceInvalid: '模型输出未通过原文依据校验', processingSubmitted: '已提交，结果会出现在处理记录中',
  emptyName: '请输入记忆库名称', emptyText: '请输入原文', emptyAuthor: '请输入陈述者称呼', inputScope: '模型只提取能从原文确定的内容；人物、来源和版本由后端保存。',
  invalidDate: '日期格式不正确', selectedMemory: '当前记忆', settings: '显示设置', language: '语言', back: '返回', birthRange: '推算出生范围', pending: '待整理',
} as const
const en: Record<keyof typeof zh, string> = {
  asserted:'Asserted', reported:'Reported', planned:'Planned', imagined:'Dream / imagined', conditional:'Conditional', undetermined:'Undetermined', modality:'Statement mode', negated:'Relation negated', yes:'Yes', no:'No', action:'Action', state:'Attribute', actor:'Actor', recipient:'Recipient', sender:'Sender', reporter:'Reporter', value:'Value', time:'Time', role:'Role', argument:'Argument', target:'Target', extractionNote:'Check relations against their sources and mark incorrect memories invalid.',
  retireMemory:'Mark this memory incorrect', retireReason:'Reason', retireNote:'This memory will leave current retrieval. Sources and history are kept; corrected material can be added separately.', retireConfirm:'Confirm invalidation', verifying:'Checking source meaning',
  preparing:'Preparing source', identifying:'Identifying statements', structuring:'Checking roles and content', embedding:'Indexing memory', reflecting:'Reviewing identity evidence', done:'Finished', partial:'Partially completed', mixed:'Across stages', biography:'Age evidence', age:'Completed years', asOf:'Age reference date', addAge:'Record age',
  conflict:'Conflicting age evidence', estimated:'Range estimated', birthUnknown:'Birth range unknown', ageAssumption:'Some age reports use an unspecified convention; estimates assume completed years',
  stageStart:'Start range', stageEnd:'End range', openEnded:'Onward', jobDetail:'Processing details', unresolved:'Unresolved content',
  inspectJob:'Inspect result', phase:'Current step', inputJob:'Extract source', reflectJob:'Identity reflection', stale:'Sources changed. Regenerate these insights.',
  rangeNote:'Derived from age and reference date; uncertain boundaries remain ranges.', snapshotNote:'Viewing the cited historical snapshot',
  usedRanking:'Confirmed uses affect subsequent retrieval order and preserve the source content.',

  app: 'Her Memories', tagline: 'Memory · Connection · Growth', library: 'Memory libraries', newLibrary: 'New library', libraryName: 'Library name', create: 'Create', cancel: 'Cancel', save: 'Save',
  graph: 'Memory graph', timeline: 'Life timeline', personality: 'Identity insights', memories: 'Memories', sources: 'Source evidence', ingest: 'Add memory', search: 'Search memories', searchPlaceholder: 'What does she remember?',
  refresh: 'Refresh', more: 'Next', previous: 'Previous', emptyLibrary: 'No memory libraries yet', emptyMemories: 'This library has no memories yet', begin: 'Start with a real experience',
  noSelection: 'Choose a memory to explore its connections and sources', detail: 'Component details', reference: 'Content reference', kind: 'Type', relation: 'Relation', version: 'Version', uses: 'Uses',
  noEvidence: 'No source evidence is attached to this component', noStrength: 'Retrieval strength has not been computed', selectNode: 'Select a node to inspect it', source: 'Source', inputText: 'Original text', inputPlaceholder: 'Record an experience, a conversation, or a clearly expressed fact…',
  author: 'Source speaker', selfAuthor: 'The memory subject', otherAuthor: 'Someone else', authorName: 'Speaker name', sourceDate: 'Source date (leave blank if unknown)', submit: 'Extract and save',
  jobs: 'Processing', queued: 'Queued', running: 'Running', completed: 'Completed', failed: 'Failed', cancelled: 'Cancelled', noJobs: 'No processing jobs',
  loading: 'Loading', modelReady: 'Local models', modelUnavailable: 'Model not configured', unknownTime: 'Date unknown', childhood: 'Childhood', adolescence: 'Adolescence', adulthood: 'Adulthood', unknown: 'Unknown',
  noTimeline: 'No timeline records yet', noPersonality: 'No identity insights yet', generatePersonality: 'Build identity insights', hypotheses: 'Model inference', supported: 'Directly supported',
  coreMemories: 'Core memory candidates', evidenceCount: 'sources', zoomIn: 'Zoom in', zoomOut: 'Zoom out', resetView: 'Reset view', markUsed: 'Record this use', useRecorded: 'Use recorded and included in subsequent retrieval ranking',
  person: 'Person', object: 'Object', place: 'Place', concept: 'Concept', component: 'Memory component', evidence: 'Evidence', searchResults: 'Search results', noResults: 'No available memories found',
  score: 'Semantic similarity', openMemory: 'Open memory', close: 'Close', total: 'Total', items: 'items', stagePolicy: 'Stages are display categories, not determinants of personality',
  inferenceNote: 'Identity insights are sourced model interpretations, not psychological diagnoses.', networkError: 'Cannot connect to the memory service', requestFailed: 'The request could not be completed', invalidInput: 'Please check the input',
  modelFailed: 'The local model request failed', evidenceInvalid: 'Model output did not pass source verification', processingSubmitted: 'Submitted. Progress will appear in Processing.',
  emptyName: 'Enter a library name', emptyText: 'Enter the source text', emptyAuthor: 'Enter the speaker name', inputScope: 'The model extracts only supported content. The backend records identity, sources and versions.',
  invalidDate: 'Invalid date format', selectedMemory: 'Selected memory', settings: 'Display settings', language: 'Language', back: 'Back', birthRange: 'Estimated birth range', pending: 'Pending',
}
export type MessageKey = keyof typeof zh
export const translator = (locale: Locale) => (key: MessageKey) => locale === 'zh-CN' ? zh[key] : en[key]
export type Translate = ReturnType<typeof translator>

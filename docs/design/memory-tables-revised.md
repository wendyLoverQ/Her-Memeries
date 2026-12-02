# 记忆底层数据设计（修订稿）

日期：2026-12-02。状态：已形成初始 DDL 与连续 V2–V8 迁移，当前服务 Schema V8。核心内容基线 35 表，加作业／生涯／人格 7 表，共 42 张 STRICT 表；实测范围见开发计划。

当前职责边界：调用方在自己的应用中用大模型生成结构化记忆，再调用本服务 API；本服务只校验、存储、建立向量索引和检索。Elya 仅为一个接入示例，接口与配置不依赖它的私有格式。

原稿：TraeCode／GLM／GLM-5.4。本次重写：Codex／GPT-6／模型 ID 无法确认。

## 0. 本稿解决什么

目标是面向酒馆式高级记忆服务的底层数据设计。这里确定数据对象、载荷、身份、引用、版本、状态与向量的对应关系；对话场景只用于检验结构，不在本稿编写提示词或提取算法。输入输出的最小执行边界及分阶段实现见[后端开发计划](../development/backend-plan.md)。

用户已确认：**涉及向量表示时，必须由实际的向量模型（Embedding 模型）生成。** 不用哈希、随机数或自行拼装的数值代替模型输出。本次试验复用 Elya 已有的 EmbeddingGemma 300M Q8_0；实际参数与试验边界见 §7.4。

本稿作出以下工程选择：

1. 保留实体、类型化成分、经历／适用范围及显式关系，不以一段总述或一个向量替代内容。
2. 内容版本、计算状态版本和模型表示分别保存。内容不变而状态变强时，不复制内容，也不因此重新计算向量。
3. 区分稳定身份引用和固定版本引用；每种载荷明确允许哪一种，读取历史时不暗中跟随最新版本。
4. 原始材料保存可取回的正文或字节；字段级依据定位到材料片段或确定版本的前提成分。
5. 报告值保留原词、实际数值及尺度；计算值另行说明计算规则和输入，二者不互相冒充。
6. 内容只追加版本；修订、退休及派生表示失效保留可追溯关系。没有旧格式兼容、存量搬运或真实数据库迁移。

[内容契约](memory-definition.md)随本稿同步引用与状态语义。[物理表设计](memory-tables.md)与现有检查脚本已同步本稿；生涯、核心候选和模型作业的 V2–V8 扩展见该文。研究文档中的旧表名仅保留历史语境。

## 1. 从已有证据到数据对象

先采用已有研究所要求保留的区别，再选择存储对象。下表中的工程对象不是已证实的脑内格式。

| 已有依据 | 需要保留的区别 | 本稿的工程表示 |
| --- | --- | --- |
| [定义 §2、R2、E1–E2](../research/memory-definition-reading/03-definition.md)：项目、关联及情境可区分；关联需要显式表达 | 同一个人／物可出现在不同经历，角色随经历改变 | 共享 `entity`；独立成分；`occurrence_binding`；类型化角色与目标 |
| 定义 R3、E3–E4；[内容契约 §2.4、§6、§9](memory-definition.md) | 发生情境、实际获得情境、系统写入时间不同；实际来源与来源认定可以错配 | 时间／地点值；`acquisition`；`component_source_belief`；系统变更序号 |
| 定义 §4.1、E5；[机制综合 §3.1](../research/human-memory-mechanism-synthesis.md) | 内容、可访问表现、精度及主观报告不能用同一含义代替 | 成分内容、原始状态报告、带规则身份的计算状态分开 |
| 定义 §4.2、E6 | 部分内容或状态可变，其余保持；新增信息不等于必须覆盖全部旧内容 | 稳定成分身份、独立内容版本、独立计算状态历史 |
| 内容契约 §4、§10 | 互斥解释要整组保留；证据需要指到确定字段与材料位置 | 同一范围下的候选绑定；固定版本／字段引用；材料片段与依据行 |
| 内容契约 §5–§9 | 行动、关系、五感、条件、目标具有具体载荷与绑定 | 保留这些类型；载荷逐项列在 §4，表按载荷形状组织 |
| 用户确认的“使用后加深”要求 | 使用可以只改变原成分的状态，内容仍是原内容 | 激活记录、计算版本及直接关联触发记录的状态版本 |
| 用户确认的向量模型前提 | 模型表示必须能追溯生成对象、输入与模型，内容修订不能留下错误对应 | 向量空间、生成配置、成分向量与依赖清单 |

行动、状态、条件、目标、身体感受及部分感官属性继续按内容契约保留；[66 篇对照表 §6.1](../research/memory-definition-reading/03-definition.md)没有为其中所有项目提供独立区分证据。它们在本稿中属于既有工程载荷，不增添生物学背书。

实验没有给出统一增强量、遗忘公式或一条记忆的唯一粒度。本稿不预填这些数值，也不把一次提取成功、置信度或向量相似度定义为内容正确概率。

## 2. 身份、时间与引用

### 2.1 三种内容身份

| 身份 | 含义 | 哪些变化不改变身份 |
| --- | --- | --- |
| `entity_id` | 一个记忆库内可复用的人物、对象、地点或概念 | 在不同经历里出现；当时记住的名字不同 |
| `component_id` | 一个范围内可独立被引用的成分 | 对这个成分进行内容修订；对其当前内容进行强化 |
| `binding_id` | 同一次发生，或同一个一般知识的适用范围 | 分多次获得补充成分；修正其中一项内容 |

`memory_id`是可被整体指认的内容集合，`binding_id`负责其中一次发生或一个适用范围的组合约束。两者保留不同职责：例如“那次见面”这条记忆可以包含“咖啡店聊天”和“出门后归还钥匙”两个发生；整体提及时用 memory，时间／地点分别绑定具体发生，不能互相传播。它不是按输入文档自动形成的任意大容器。相同人物、地点或文字不自动合并身份、记忆或范围。

成分的记忆归属、绑定归属与种类固定。实质上变成另一项内容、另一次发生或另一个候选时，建立新成分；不借“修订”移动其身份归属。

### 2.2 库内变更序号与内容版本

每个 `subject`代表一个记忆库上下文，即记忆拥有者；不是一句话的说话人。所有拥有者相关表携带 `owner_id`，并以复合键限制跨库引用。subject.self_entity_id 在库级明确“我”对应哪个人物实体，正文不增加 `self_ref`。输入材料中的第一人称先归属该段实际说话人，不能无条件绑定为库拥有者。

`change_seq`是同一库内连续递增的**工程提交序号**，由一次原子数据变更取得。内容新增／修订、状态变化和持久向量写入都可推进它。它不代表经历时间、记忆强度或认知时钟。每个已提交序号对应一条 `change_set`；只有整个变更满足完整性要求才提交。

`component_revision`是单个成分的内容版本。成分版本在快照序号 S 可见的条件为：`valid_from_seq <= S`，并且 `valid_to_seq`为空或大于 S。每个成分最多有一个当前版本。只改变计算状态时，内容版本及有效区间不变。

`memory`不再另设一套独立的修订号。`MemorySnapshot = {memory_id, change_seq}`用同一个库内快照读取集合、成分与状态，避免跨记忆引用分别处于无法对齐的修订时点。

发生时间与获得时间使用明确的时间值；写入时间存储在 `change_set.recorded_at`。不知道事件年份、时区或时间时保持未知，不从提交时间补齐。

### 2.3 两类引用

| 引用 | 载荷 | 解析规则 |
| --- | --- | --- |
| `ComponentRef` | `component_id` | 表示稳定身份；在调用者明确给定的同库快照 S 中解析该成分版本 |
| `ContentRef` | `component_id, component_revision` | 精确指定内容版本；不跟随当前版本 |
| `FieldRef` | `component_id, component_revision, field_path` | 精确指定版本中的字段或稳定子项 |

`ComponentRef`若在 S 中没有可见版本，结果为明确的“该快照下无有效内容”，不自动转为旧版或最新版。`ContentRef`可以合法指向已经关闭的历史版本；它表示引用历史，不表示历史内容仍然是当前认识。

固定版本冻结目标自己的载荷，不隐含“冻结整个关联图”。若需要对整个相关图作历史解释，必须同时指定 `change_seq`。向量生成另保存本次实际展开的所有内容版本，见 §7。

| 载荷位置 | 引用选择 | 原因 |
| --- | --- | --- |
| 发生时间／地点的 `event_ref` | `ComponentRef` | 描述同一次发生；修正参与者不应切断时间、地点与发生身份的联系 |
| 普通角色直接指向人物／物体／概念 | `entity_id` | 表达身份，不永久固定角色 |
| 角色指向某个参与成分 | 由语义槽明确声明身份或快照引用 | 不能由写入方在同一槽随意切换含义 |
| 告知内容、引述、定义依据、条件前提、期望内容 | `ContentRef`，必要时 `FieldRef` | 保留当时所指的具体内容，不随另一项认识更新而改写原话或原条件 |
| 来源认定、状态报告、计算状态、内容依据 | `ContentRef`或 `FieldRef` | 必须知道究竟是在评价或支持哪个版本 |
| 相对时间锚点 | 明确标注身份或快照引用 | 事件相对定位可引用发生身份；实际获得记录中的锚点必须固定版本 |
| 向量生成依赖 | 固定记录实际解析出的内容版本，同时记录解析模式 | 既能复现输入，又能发现当前身份引用已解析到新版 |

字段路径采用受控路径：载荷标量列，或 `targets/{target_id}/...`、`attributes/{attribute_id}/...`等稳定子项。没有数组下标路径。子项沿用相同语义身份时才保留 ID；改变目标身份或字段含义时使用新子项身份。

### 2.4 同一范围内的候选结合

`occurrence_binding.alternative_of_binding_id`为空时是根范围；非空时是该根范围的一组候选内容。候选必须与根范围属于同一记忆、相同 scope，且只能一层，不递归嵌套。

根范围保存候选共同成立的成分，各候选保存成套的差异。一次完整解释由“共同部分＋一个候选部分”组成，不把不同候选里的角色、日期和属性自由拼接。不同发生使用不同根范围；不同记法使用同一根范围下的候选。

候选之间的比较、冲突认识或支持关系，可以通过显式关系及固定版本引用表达。候选数值概率、自动选择规则不在本稿预设。

## 3. 存储对象与字段

以下核心内容表已落成 DDL，全部采用 SQLite STRICT。表数由对象职责得到，不以减少或增加表数为目标。

本稿核心内容基线列 35 张表，当前服务另有 7 张模型／生涯派生表。内容身份与版本、材料依据、报告、使用记录及模型表示各自承担明确职责。计算状态直接记录触发获得／激活与前态，不建立通用计算规则执行器或任意输入图。`change_set`替代记忆修订登记，`component_evidence`统一获得到成分的映射。

共同类型约定：`*_id`为 TEXT 不透明身份；序号／版本为正 INTEGER；布尔为 INTEGER 0/1；系统时刻为 UTC 微秒 INTEGER；实际事件时间另见时间值。`owner_id`在所有内容及其子表中显式存在；词表、量表、计算规则和模型配置属于不可变工程登记。

计数、序号及系统微秒时间使用 INTEGER；持续时间、距离、实际量表数值和计算状态使用有限 REAL，并带明确单位或尺度。原词与材料保留其原始精度，不做未经定义的单位转换。只有 Literal 明确要求精确保留的十进制字面量使用规范 TEXT `value_decimal`，不能按字符串作数值排序；它不扩散为所有测量字段的统一存储类型。向量使用 §7 指定的 float32 编码。

### 3.1 库、实体与成分身份

| 表 | 字段 | 约束与职责 |
| --- | --- | --- |
| `subject` | `subject_id, external_key, self_entity_id, current_change_seq, display_name` | 拥有者上下文；self_entity_id 唯一指向本库 person 实体；创建主体和自身实体同一事务完成；当前序号与变更记录原子推进 |
| `change_set` | `owner_id, change_seq, operation_key, request_sha256, recorded_at, reason_text, is_sealed` | 主键为 owner＋序号；同库 operation_key 唯一；原因是审计说明，不把实验现象硬编码成完备原因枚举 |
| `entity` | `owner_id, entity_id, kind, resolution_state, identity_namespace, identity_key, created_seq` | kind 为 person/object/place/concept；已识别外部身份的 namespace＋key 在库内唯一；未识别身份不填假 key |
| `memory` | `owner_id, memory_id, created_seq, retired_seq` | 显式内容集合；退休是存储生命周期标记，不表示遗忘程度 |
| `occurrence_binding` | `owner_id, memory_id, binding_id, scope, alternative_of_binding_id, created_seq, retired_seq, description` | scope 为 occurrence/applicability；描述是范围说明，不承担成分内容 |
| `memory_component` | `owner_id, component_id, memory_id, binding_id, kind, created_seq` | 稳定身份、归属及种类；无内容值或强度列 |
| `component_revision` | `owner_id, component_id, component_revision, valid_from_seq, valid_to_seq` | 内容版本头；与明细及其全部子项形成一次不可变内容版本 |

实体的名字、别名和当时的称呼保存在 `component_entity_ref`及其 alias 槽中，不在 `entity`再维护一个会暗中改变全部历史记忆的内容标签。实体的身份登记信息不代替记忆内容；身份消歧结果也不能无说明地改写既有成分目标。

不同名字已知指同一实体时，继续使用同一个 entity_id，通过人物成分的名称和 alias 保存称呼。先前已建立两个实体、后来确认同一身份时，使用带证据的 Relation `same_identity`，两个实体分别放入 left/right 角色；明确判断为不同身份时用 `distinct_identity`。只有 asserted 的同一性认识可参与当前身份解析，undetermined 只保留疑似关系，不自动归并。规则两端须同库、同种类且不同 ID；同一快照内不能同时有效地确认同一与不同。原始实体和历史引用不批量改写；判断改变时修订该关系。此处增加明确词表语义，不另建实体迁移／合并框架。

### 3.2 类型化内容载荷

下列每张表均含 `owner_id, component_id, component_revision`，复合外键指向版本头；表中只列其余载荷。相同 kind 恰有其规定的一份主载荷；condition、goal 的主载荷是 §4 规定的引用组，不创建空明细表。

| 表 | 其余载荷字段 | 对应 kind |
| --- | --- | --- |
| `component_entity_ref` | `entity_id, remembered_label, category_entity_id` | person/object/concept；category 只用于 object |
| `component_symbol` | `rule_id, negated, modality` | action/relation/state/association；状态使用属性规则，关联使用关系规则；不适用的列为空 |
| `component_event_time` | `event_component_id, time_id` | event_time；event 为稳定发生身份 |
| `component_event_place` | `event_component_id, place_id` | event_place；event 为稳定发生身份 |
| `component_sensation` | `modality, negated` | sensation；modality 为 visual/auditory/olfactory/gustatory/tactile |
| `component_sensation_attribute` | `attribute_id, attribute_rule_id, value_kind, value_text, value_num, value_unit, value_scale_id, value_symbol_rule_id, ref_component_id, ref_component_revision, fragment_id` | 感官属性子项；数值、原词、符号、固定成分引用、材料片段按属性规则选择 |
| `component_feeling` | `feeling_text, body_part_rule_id, intensity_text, intensity_num, intensity_scale_id, valence_text, valence_num, valence_scale_id, arousal_text, arousal_num, arousal_scale_id` | emotion/body_sensation；身体部位只用于身体感受，效价和唤醒只用于情绪 |
| `component_perspective` | `observer_entity_id, viewpoint, origin, ownership_text, ownership_num, ownership_scale_id` | perspective；viewpoint 为 first_person/observer/undetermined，origin 为 encoding/retrieval/undetermined |
| `component_source_belief` | `believed_method_rule_id, believed_source_entity_id` | source_belief；允许未知，不从实际来源自动填入 |
| `component_target` | `target_id, slot_kind, slot_symbol, target_kind, entity_id, target_component_id, target_component_revision, field_path, value_text, value_decimal, value_unit, value_scale_id, value_boolean, value_symbol_rule_id, variable_name, variable_type, fragment_id` | 全部类型化角色、目标、引用与字面量；具体约束见 §4 |

人物、身体感受等不需要第二个 kind 列；种类以 `memory_component.kind`为准。模型不能绕过 kind 把任意字段写进另一类载荷。

### 3.3 时间、地点与词表

| 表 | 字段 | 约束与职责 |
| --- | --- | --- |
| `time_value` | `owner_id, time_id, surface_text, earliest_text, latest_text, precision, timezone_name, duration_min, duration_max, duration_unit, created_seq` | 不可变值；日历、相对时间、持续时间可分别未知；保留无法消歧的原词 |
| `time_relative` | `owner_id, time_id, relative_id, anchor_kind, anchor_component_id, anchor_component_revision, relation, offset_min, offset_max, offset_unit` | relation 为 before/after/overlap/undetermined；anchor_kind 为 identity/snapshot |
| `place_value` | `owner_id, place_id, place_entity_id, created_seq` | 不可变值；地点身份允许未知 |
| `place_spatial_relation` | `owner_id, place_id, relation_id, relation_rule_id, reference_entity_id, distance_min, distance_max, distance_unit` | 本值对象记录具体参照实体；带变量的空间规律通过 Relation＋Condition 表达 |
| `semantic_rule` | `rule_id, rule_key, version, rule_kind, definition, value_form, sense_modality` | 不可变；kind 为 action/relation/attribute/slot/method/access_path/sensation_attribute/spatial_relation/body_part；sense_modality 仅用于感官属性 |
| `semantic_rule_slot` | `rule_id, slot_symbol, slot_kind, target_type, entity_kind, reference_mode, min_count, max_count` | 声明行动／关系槽的目标类型及引用模式；同一符号的规则修订使用新 rule_id |
| `scale` | `scale_id, scale_key, version, value_form, unit, lower_num, upper_num, description` | 说明实际尺度；文字量表可以没有数值上下界；不据量表登记给内容补默认值 |

日历值采用相同精度的上下界，时区未知时不补默认时区；上下界按时间语义校验。持续时间、间隔及距离的数值边界必须有单位；持续时间和距离不为负。新时间／地点值连同其子项一次完成，使用后不追加子项改变其含义。

### 3.4 原始材料、获得与依据

| 表 | 字段 | 约束与职责 |
| --- | --- | --- |
| `material` | `owner_id, material_id, sha256, media_type, byte_length, storage_kind, inline_bytes, storage_key, width_px, height_px, duration_us, created_seq` | 原始字节不可变；storage_kind 为 inline/file；正文或外部定位恰有一种 |
| `material_fragment` | `owner_id, fragment_id, material_id, selector_kind, byte_start, byte_end, time_start_us, time_end_us, x_px, y_px, width_px, height_px, created_seq` | selector 为 whole/utf8_bytes/media_time/image_rect；按类型仅填写相应载荷 |
| `acquisition` | `owner_id, acquisition_id, material_id, access_path_rule_id, source_actor_entity_id, acquired_time_id, acquired_place_id, source_namespace, external_key, created_seq` | 一次实际获得；材料、提供者和获得情境允许未知；已提供外部身份时 namespace＋key 库内唯一 |
| `component_evidence` | `owner_id, evidence_id, component_id, component_revision, field_path, evidence_kind, acquisition_id, fragment_id, premise_component_id, premise_component_revision, premise_field_path, created_seq` | kind 为 acquisition/premise；分别指向获得记录及可选材料片段，或固定版本的前提内容 |

`component_evidence`承接“获得情境针对哪些成分”的对应关系，不再平行保留另一套 `acquisition_context_ref`。同一成分可有多次获得；同一次获得可支持多个成分或字段。来源记录及依据增加，不必改写原有内容。

材料片段使用半开范围：文本为 UTF-8 字节 `[start,end)`且边界不截断字符；音视频为从材料起点起算的微秒范围；图像为原图像素矩形，必须位于原图尺寸内。whole 没有坐标载荷。不知道位置时引用整个材料，不能伪造精确片段。

file 的 storage_key 是配置的材料根目录下不可变对象的相对键，不是任意绝对路径或临时下载 URL。根目录由运行配置提供，本稿不指定本机路径。发布材料行前必须已经能按该键读到与长度／摘要一致的字节；只有摘要而没有正文或定位不算保存成功。这里仅定义存储契约，不执行现有文件的复制或迁移。

依据行可以在后续变更中追加，表示后来取得的新依据；其 `created_seq`决定何时可见，不能倒灌进早期快照。材料依据和前提关系说明数据从哪里来，不自动证明内容真实，也不自动成为主体的来源认定。

### 3.5 报告、激活与计算状态

| 表 | 字段 | 约束与职责 |
| --- | --- | --- |
| `component_state_report` | `owner_id, report_id, component_id, component_revision, field_path, state_kind, value_text, value_num, value_unit, scale_id, reporter_entity_id, reported_at, created_seq` | 原始报告／测量记录；kind 为 strength/precision/remember/familiar/confidence/vividness；只追加，不作为默认计算状态 |
| `component_activation` | `owner_id, activation_id, source_namespace, event_key, component_id, component_revision, activation_kind, occurred_at, created_seq` | 一次已明确归属到成分版本的激活；kind 为 retrieval/use；同库 namespace＋event_key＋成分版本唯一 |
| `component_state_revision` | `owner_id, state_id, component_id, component_revision, calculation_version, state_version, previous_state_id, acquisition_id, activation_id, value_num, evaluated_at, created_seq` | 成分的提取强度结果；初始化直接关联获得，使用后更新直接关联激活；保留前态与计算版本，不保存任意计算输入图 |

### 3.6 模型表示

| 表 | 字段 | 约束与职责 |
| --- | --- | --- |
| `embedding_space` | `space_id, provider_key, model_key, model_revision, model_artifact_sha256, input_modality, dimension, element_type, pooling, normalization, distance_metric` | 不可变比较空间；必须对应实际模型及可识别版本，本地权重必填摘要，dimension 为实际输出维度 |
| `embedding_profile` | `profile_id, space_id, profile_key, version, projection_definition, document_prefix, query_prefix, add_special_tokens, parse_special_tokens, context_limit, runtime_key, runtime_version` | 初版明确采用文本编码；保存确定的展开定义、模型前缀、分词选项、长度约束及运行时版本，不将未知截断策略藏在适配层 |
| `component_embedding` | `owner_id, embedding_id, component_id, component_revision, profile_id, source_snapshot_seq, input_material_id, dependency_digest, vector_bytes, created_seq, valid_to_seq` | 一次模型输出；主目标固定到内容版本；模型实际输入作为材料保留；向量不承担内容真值 |
| `embedding_dependency` | `owner_id, embedding_id, dependency_id, dependency_kind, component_id, component_revision, field_path, fragment_id, resolution_mode` | 实际展开的依赖；kind 为 component/material_fragment；记录固定引用或在快照中解析的身份引用 |

## 4. 内容载荷与绑定不变量

### 4.1 Target 的确定载荷

`target_kind`仅允许以下形式。所有无关载荷列必须为空，不能把同一行同时当人物、文本和成分引用。

| target_kind | 必须携带的值 |
| --- | --- |
| entity | `entity_id` |
| component_identity | `target_component_id`；必须在槽规则中明确允许 |
| content_snapshot | `target_component_id, target_component_revision`；可进一步给出已有 `field_path` |
| text | `value_text` |
| decimal | `value_decimal`；有实际单位／量表时同时给出 `value_unit`／`value_scale_id` |
| boolean | `value_boolean` |
| symbol | `value_symbol_rule_id` |
| variable | `variable_name, variable_type`；范围继承所属 binding 的根范围或其候选 |
| material_fragment | `fragment_id` |
| undetermined | 没有载荷；明确表示目标未知，不创建虚构实体 |

同一变量范围内，相同变量名必须具有相同类型；不同候选不因变量同名而自动联结。变量只能放入声明允许模板变量的槽，不能代替未识别的现实对象。

### 4.2 每种内容的槽

| kind | 主载荷与槽 | 必须保留的含义 |
| --- | --- | --- |
| person | entity_ref；alias 多值文本 | 人物身份与在这项内容中记住的称呼分开 |
| object | entity_ref；category 为概念实体，可未知 | 不把颜色、温度等塞进对象名称 |
| concept | entity_ref；instance、definition 为明确引用 | 定义引用具体状态／关系／条件，不能只是无含义标签 |
| action、relation | symbol；role、argument 按 semantic_rule_slot 声明 | 行为／关系符号、角色、否定及表达性质一起构成内容 |
| state | symbol 的属性规则；target、value 各一项 | 属性值明确属于目标；未知值使用 undetermined，不伪造值 |
| condition | applies_to、required、exception 引用 | 至少有适用对象和一项明确前提；空壳不能充当条件内容 |
| goal | holder 一项；desired 至少一项；reason 可多项 | 期望不表示其内容已发生；持有者未知时显式标明 |
| event_time、event_place | 稳定 event_ref 与时间／地点值 | 只修饰该发生身份；不传播到同 memory 的其他发生 |
| sensation | 感官主载荷、属性、target 一项 | target 可 undetermined；binding 不能缺失；否定感知区别于没有记录 |
| emotion | feeling；target 可多项；实际 intensity、valence、arousal | 记住的情绪与本次回忆产生的新情绪可落在不同发生范围 |
| body_sensation | feeling、body_part、intensity；posture 可选 | 身体内部感受与外部触觉分别保存 |
| perspective | observer、viewpoint、origin、ownership；position 可选 | 视角内容与身份归属分别表达；未报告归属感不补数值 |
| source_belief | believed_method/source；target 至少一项，basis 可多项 | target 为确定版本／字段；basis 是其已记录的具体依据 |
| association | symbol 的关系规则；from、to 各至少一项，basis 可多项 | 保留两端及依据；from 属于当前记忆，to 指向同库另一记忆的内容 |

`modality`沿用 asserted/reported/planned/imagined/conditional/undetermined；仅 action/relation 使用。State 被“告知、相信、想象、条件、目标”引用时，不因它是一个独立行就自动被断言为现实。其内容上下文由明确的外层关系及绑定保留。

语义规则须规定角色／参数类型与基数，以及引用身份还是内容快照。表达“说了某句话”的 message 参数必须固定内容版本，不能随着被引用认识后来改变而改变原话。

### 4.3 五感属性

| 感官 | 允许的明确属性 | 载荷 |
| --- | --- | --- |
| visual | color、shape、brightness、position_ref、motion_ref | 颜色／形状原词或符号；明暗原词／实际量表；空间与运动为固定内容引用 |
| auditory | sound_pattern、timbre、pitch、loudness、direction_ref、utterance_ref | 声音符号／不可变音频片段；音色原词；音高／响度原词或量表；方位为内容引用；话语为实际材料片段 |
| olfactory | odor_quality、intensity | 气味原词与实际强弱报告 |
| gustatory | sweetness、sourness、bitterness、saltiness、umami、other_quality | 已报告的味觉属性原词／量表，不补没有报告的维度 |
| tactile | texture、pressure、vibration、temperature_sensation | 纹理原词及实际感觉／量表，不把“温热”当物理温度测量 |

属性的 value_kind、所属感官与取值形式由不可变属性规则约束。属性行中的材料片段是真实感官材料，不能把“感官的 target 对象”临时改成材料来绕过属性载荷。没有解析话语含义时，音频片段本身仍可保存，不伪造转录。

## 5. 独立修订与读取

### 5.1 内容修订

一次内容版本由版本头、对应明细和所有内容子项组成，在创建它的同一变更中完整写入。提交后禁止改写、删除或向该版本补写角色、属性及别名；新证据和状态报告是独立的追加记录，带各自可见序号。

修订时关闭旧版本并添加新版本。时间／地点等稳定发生引用继续指向同一 component_id；证据、引述和状态报告仍固定在它们原先指向的版本。不进行整图无条件换版。

新版本的语义输入若改变，对它生成新的模型表示。未变化的成分不因同 memory 内另一个成分修订而复制。若一个未改版本的成分通过身份引用展开到了新版依赖，仅其派生向量需要重新生成，见 §7。

### 5.2 历史与退休

读取内容集合先固定 owner 与 S，再按版本有效区间取成分；稳定身份引用都在相同 S 中解析。读取固定版本证据时可以访问历史版本，但应保留它的历史身份，不把它混入当前成分集合。

退休 memory／binding／component 的当前版本时保留已有历史。活动 memory 至少有一个可指认的当前内容成分；全体内容不再活动时，可以在同一变更中退休该集合。这个完整性条件在提交前检查，允许事务内先关后开，避免唯一成分无法换版。

版本关闭表示“当前内容集合不再采用这个版本”；它不代替强度下降、某线索下提取失败或生物学遗忘。强度变化走状态记录，不关闭内容。

### 5.3 同一库内引用一致性

普通组合引用只能指向本范围的共同部分或本候选内容，不能暗中把互斥候选混为一个解释。明确表达跨记忆关联、来源依据、前提或引述的槽可以跨范围，但必须遵守其引用规则及 owner 约束。

同一库内多项内容的原子更新使用同一个 change_seq。固定引用的目标版本必须已存在，或与源版本在同一变更中建立；不得引用未来才出现的内容。合法相互关联不等于形成依据无环：内容关系允许环，形成依据不得形成自我支持循环。

## 6. 使用后的计算状态

### 6.1 报告和计算结果分别保存

`component_state_report`保存实际原词、量表回答及测量结果，不把最近一次主观报告当成计算状态。`component_state_revision`只记录当前明确需要的提取强度结果，以及计算版本、前态和直接触发它的获得／激活。

喜欢／讨厌属于关系内容，不是记忆强度。-1 到 +1 仍是标量尺度，本稿不预设统一好感度。Embedding 的坐标或文本余弦也不是态度值。

计算定义由有版本的后端实现负责，明确输入、单位、范围及初始化方式；DDL 不保存待执行公式或通用规则引擎。算法尚未确定时可以保存真实激活记录，但不制造一个强度值。缺少计算状态表示未初始化，不是零；已记录使用次数也不是已经计算出的记忆强度。

同一 `(owner_id, component_id, component_revision, calculation_version)` 在 S 时的当前结果，是 `created_seq <= S` 的最新状态版本。不同计算版本的值不混为同一尺度。

### 6.2 直接触发与原子更新

`component_activation`记录确认归属到具体内容版本的激活／使用。候选查询、重复传输不自动算新使用。同库的源事件身份与成分版本唯一；同一逻辑事件的不同技术阶段不能重复强化。

状态初始化填写 acquisition_id；由使用产生的新状态填写 activation_id；两者恰有一个。后续状态的 previous_state_id 必须是同一成分版本及计算版本的当前结果。触发记录、状态追加和库序号在同一事务提交；前态已变化则拒绝该写入。同一激活在同一计算版本下最多产生一次结果。

当前后端登记实际使用，并将使用次数纳入有版本的召回排序；没有主观强度计算公式，仍明确返回 `strength_status=not_computed`，不返回伪造的增强成功。后续算法接入后再增加对应计算动作；不需要为尚未确定的多源计算提前建立输入图。

### 6.3 内容变化与状态归属

内容未变时，状态更新不改变 component_revision、来源或向量。内容换版时，新版本先视为未初始化；当前不自动继承旧版本强度。确需继承须先定义有依据的计算方案，再调整数据契约；不为未知方案预留万能输入类型。

## 7. 向量是可追溯的模型表示

### 7.1 表示对象与模型空间

初版的持久语义检索单元是**一个成分内容版本及生成配置规定的必要上下文**。不为每个字段、每个 ID 或整条记忆无差别生成向量。也不把整段聊天的向量冒充其中每个独立成分的表示。

生成输入必须包含该成分的语义符号、角色／目标、否定与表达性质，以及配置规定的必要描述依赖；不能只把 opaque ID 交给模型当成语义。所使用的人名、概念称呼和属性都来自明确版本的内容，不由格式化器虚构。本次生成要展开的描述成分必须以明确引用组成依赖清单；projection 只格式化该清单，不执行“到全库选择最新名称／任意相关资料”的隐式查询。清单不唯一或输入不足时，报告未满足生成条件。

实际模型、模型版本／权重摘要、输入模态、维度、池化、归一化与距离度量共同确定 embedding_space。模型的可识别版本或受控部署指纹是选型要求；不假设同名的可变模型别名永远保持相同空间。query 与 document 按该模型规定的各自配置编码，必须属于同一个兼容比较空间。

profile 进一步固定结构展开及编码配置；projection_definition 保存可确定执行的格式化定义，不让生成器自由改写。文档／查询前缀是模型协议配置，不在代码另加业务提示词；本稿不编写 LLM 自动提取提示词。初版实际接入文本向量模型，其他模态材料仍保存原始字节；扩展非文本向量前须另有实际模型及明确编码契约。修改展开规则或模型配置建立新登记，不改写旧登记。本设计不执行旧向量迁移，也不预设自动重算历史数据。

### 7.2 生成输入与依赖

模型实际输入保存为 material；它是由类型化内容派生的输入材料，不是替代全部内容的总述字段。原材料、结构化内容与生成输入可以是不同的材料对象，来源与用途必须保持清楚。

component_embedding 同时记录根成分版本、source_snapshot_seq 和显式依赖清单。新加的别名／资料不自动改变旧表示的输入定义；需要采用新描述时，明确创建新表示并在同一提交关闭原表示。清单覆盖此次展开的根成分、其他描述成分及材料片段；身份引用记录它在快照中解析到的版本，固定引用记录其指定版本。引用的语义规则与量表自身不可变，其 ID 已在这些内容及配置中固定。

`dependency_digest`按确定顺序对完整依赖清单与 profile 身份计算摘要，仅用于识别输入依赖是否相同。它不是语义向量。不能仅凭根成分版本未变化就认为其所有展开依赖仍然有效。

### 7.3 存储与有效性

向量本体采用有限 float32、小端序 BLOB；字节长度必须为 `4 × dimension`。编码、归一化方式和维度写在模型空间中；不在读取时猜测。模型接口输出到该格式的转换必须校验有限性、维度及空间要求，不接受填零、截断或随机补齐。

对于当前检索，向量有效需要同时满足：owner 正确、表示本身尚未关闭、根版本在读取快照有效、profile／space 是本次选择的配置、所有 resolved_identity 依赖在该快照仍解析到相同版本。fixed_snapshot 依赖允许指向历史内容，因为引述本就可能包含历史内容。

内容或身份依赖变化后，旧向量仍可作为历史生成记录保留，但不作为当前表示使用。重新生成建立新的 embedding_id；若仅模型换版，内容与计算状态不因此换版；若仅强度变化，向量不因此失效。

查询向量是本次查询的临时模型输出，不自动变成持久记忆。距离排序不能代替实体身份、事实相等、否定、时间适用范围或来源判断。

BLOB 持久化不等于已具备向量索引。向量索引必须以 owner、space、profile 和可见版本限定候选，并返回对应 embedding_id；索引是可重建的派生结构，主数据仍在上述表中。具体索引实现需要后续选型与实测，本稿不假定普通 B-tree 能执行向量近邻查询，也不采用把全库向量载入进程后过滤的方案。

### 7.4 复用 Elya 的小样本试验

已核对 Elya 的 `appsettings.json`、路径解析和 `LocalTextEmbeddingClient`，直接使用其现有模型及 llama.cpp 运行时，未修改 Elya 配置或正式数据库。模型为 `google/embeddinggemma-300m-q8_0-0f741b5`，权重修订 `0f741b5a6585bd53aeb15cd1372c56f2a0f65e12`，文件 SHA-256 为 `b5ce9d77a3fc4b3b39ccb5643c36777911cc4eb46a66962eadfa3f5f60490d63`。

实际配置：768 维、mean pooling、L2 归一化、float32；运行时 llama.cpp b10569，固定 CPU、2 线程，context 512。文档前缀为 `title: none | text: `，查询前缀为 `task: search result | query: `。真实分词后，8 个文档输入为 25–45 token，没有截断。

从本地微博文件选择 8 条手工标注的成分，保留原材料、字节位置、作者和试验拥有者的区别；不是自动提取结果。向量以 BLOB 写入实验 SQLite，关闭后重新打开、从读回向量计算余弦。5 个预先指定的有答案问题 Top-1 为 5/5；2 个无充分答案的问题仍返回了近邻，因此不能把近邻当成事实答案。

四句额外的人工对照中，“我喜欢阿宁。”与“我讨厌阿宁。”的余弦为 0.8074。这个结果说明本次模型的语义相近不能直接表示喜恶同向，更不能充当一个人的好感度；它不代表所有模型或任务的统一规律。

本地试验记录 `artifacts/weibo-vector-trial-20261202/run-02/README.md`（含原文片段，不随源码提交）包含原始分数、数据与执行脚本位置。首次试写因实验脚本 SQL 占位数错误中止，修正后完成，未改样本／查询迎合结果。材料摘要、768 维有限数值、数据库读回及原文件未变化的检查通过。实验中的 sample_* 表只承载样本，不是正式业务 DDL；本次没有验证强化公式、完整版本图、自动提取或大规模检索效果。

## 8. 必需索引与完整性边界

只列由已确定读取方式直接需要的索引，不预设未发生的性能结果。

| 读取／约束 | 索引或唯一性 |
| --- | --- |
| 同库实体外部身份定位 | owner＋namespace＋identity_key，已识别值唯一 |
| 活动记忆的内容集合 | owner＋memory_id＋component_id；成分版本有效区间索引 |
| 根范围／候选的成分 | owner＋binding_id＋component_id；绑定 parent 索引 |
| 确定成分的版本 | owner＋component_id＋component_revision 唯一；当前开放版本最多一个 |
| 沿目标查关联 | component_target 的 owner＋目标身份／版本＋slot_kind；时间／地点的 event_component_id 索引 |
| 材料、获得和字段依据 | owner＋material_id／acquisition_id；owner＋成分版本＋field_path＋created_seq |
| 激活事件去重 | owner＋source_namespace＋event_key＋成分版本唯一 |
| 当前／历史计算状态 | owner＋成分版本＋calculation_version＋created_seq 降序；state_version 唯一 |
| 向量记录与反向失效定位 | owner＋根版本＋profile_id；依赖目标身份／版本反向索引；同 profile 与相同依赖摘要的根表示不得重复登记；同根版本＋profile 最多一个未关闭表示 |

内容版本及不可变值对象在创建事务结束后封存，不能通过补写子表改变历史。独立追加的来源依据、报告、激活、状态和向量有自己的 created_seq；它们不改变当时内容。

SQL 约束、触发器及提交前完整性视图共同保证所有者、引用类型、载荷唯一性、种类匹配、范围关系、字段路径、必要槽、版本区间及依据无自我支持循环、状态前态链有序。单条语句的通过不代表整个变更完成。

写入方在同一事务中、COMMIT 前检查完整性视图并要求为空；失败回滚整个变更。向量生成本身不在数据库事务里等待模型：生成结果提交时再次核对它记录的输入与依赖，不能把过期结果登记为当前表示。

## 9. 数据推演

以下是设计层的逐项推演和后续 DDL 验证要求，不是已经执行通过的测试。

| 场景 | 应有的数据变化 | 必须保持的关系 |
| --- | --- | --- |
| “阿宁喜欢苹果”被使用一次 | 对该关系内容版本登记 activation，已有明确算法时追加 state_revision；未接入算法时仅登记使用且标明未计算 | 原 component_revision、来源与向量不变；不能用使用计数伪装强度 |
| 同一次使用重复提交 | 命中同一激活事件身份，不允许再登记一份相同强化结果 | 不因重复传输产生第二次加深 |
| “阿宁递给我苹果”修正为“小林递给我苹果” | 同一行动身份产生新内容版本 | 时间／地点继续指向该发生身份；早期快照仍解析出阿宁；引述 v1 的证据仍是 v1 |
| “可能是阿宁周五送的，也可能是小林周六送的” | 同一根范围下保存两组候选，公共内容放根范围 | 不组合出阿宁周六或小林周五；各候选状态与来源可分别记录 |
| 她说“我很确信”，但没有计算状态 | 追加 confidence 报告 | 不由这句话制造 retrieval_strength，不补默认数值 |
| 后来取得支持某个属性的新材料 | 增加 acquisition、fragment 和指向字段的 evidence | 原成分内容可以不变；早期快照看不到后加依据 |
| 听见声音但未辨明话意 | 保存原音频与片段，感官属性引用片段 | 不强制制造一段转录或一项已理解的含义 |
| 仅更换向量模型 | 登记新空间／配置并按需生成新的表示 | 内容身份、内容版本、计算版本与状态值不自动改变；两个空间不混比 |
| 根内容不变，但展开的描述成分变了 | 依赖检查发现 resolved_identity 已换版；形成新的 embedding | 不继续把旧输入的向量当成当前输入表示；固定引述依赖不随之改变 |
| 暂时未提取出某项内容 | 不因一次失败关闭或删除内容 | 当前访问结果与历史内容是否存在分开 |
| 活动集合唯一成分换版 | 在同一变更中关闭旧版、建立新版，再检查最终集合 | 不因中间暂时为空而无法修订；历史仍可读取 |

## 10. 尚需确定的实施参数与验证状态

本稿已经给出对象、字段及数据关系；以下参数不能从表结构或现有实验直接填出：

- retrieval_strength 的初始化、计算定义、合法范围，以及内容换版时是否延续状态。正式写入计算结果前必须有明确并验证过的后端计算版本。
- 各类成分的确定 projection 与实际长度边界。小样本已复用 Elya 模型，但手工标注与输入不代表所有类型的自动展开已经实现；不能以短样本成功替代完整输入契约的验证。
- 向量索引的具体实现及其 owner／版本过滤能力；需要按实际数据与目标查询验证，不能仅凭表结构宣称效果或性能。
- 材料根目录等运行配置。它们由明确配置提供，不在设计稿中猜测路径。

本次已重写结构设计、同步内容契约，并完成上述获授权的小样本模型试验；原始微博与 Elya 数据未改写。没有生成正式 DDL，没有运行真实数据库迁移。执行旧检查脚本时在读取 `memory-tables.sql`处遇到 FileNotFoundError，未进入 31 项检查；因此不能把旧检查记为通过。落实本稿时须同时实现对应 DDL，并让已有门禁真实覆盖本稿的内容、状态、引用及向量不变量后通过，不用旧表数量断言或修改通过标记代替验证。

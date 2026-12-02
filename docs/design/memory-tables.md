# 记忆库物理表与持久化约束

日期：2026-12-02。当前服务使用 SQLite 3.54.1、Schema V7；初始基线 35 张表，V2 增加 7 张，V3 调整人格版本与种入已实测契约，共 42 张 STRICT 表。内容语义见[修订设计](memory-tables-revised.md)，实现与验证见[开发计划](../development/backend-plan.md)。

## 1. 表按职责分组

| 职责 | 表 |
| --- | --- |
| 拥有者、身份、内容范围与版本 | subject、change_set、entity、memory、occurrence_binding、memory_component、component_revision |
| 语义规则与测量尺度 | semantic_rule、semantic_rule_slot、scale |
| 类型化载荷 | component_entity_ref、component_symbol、time_value、time_relative、place_value、place_spatial_relation、component_event_time、component_event_place、component_sensation、component_sensation_attribute、component_feeling、component_perspective、component_source_belief、component_target |
| 原始材料与出处 | material、material_fragment、acquisition、component_evidence |
| 报告与使用状态 | component_state_report、component_activation、component_state_revision |
| 模型表示与依赖 | embedding_space、embedding_profile、component_embedding、embedding_dependency |
| V2：模型执行、生涯、自我整理 | Prompt、processing_job、biographical_claim、temporal_projection、personality_revision、personality_item、personality_evidence |

模型不会输出这些表。一段话先识别完整表达及原文编号；后续角色提取直接读取被选中的原文，避免把前一步改写误当事实；实体身份、成分版本、材料位置、向量与作业状态由后端建立。自动提取当前使用人物／对象／概念引用及关系框架；保留的五感等载荷有 DDL 定义，但尚未接入自动提取，不能宣称全类型模型识别已经完成。

## 2. 内容与来源

`subject.self_entity_id` 在库级指认记忆拥有者。“我”按实际陈述者绑定；他人的资料仍属于库内可被记住的人。相同名字不会自动合并人物；自动导入 API 也允许调用方用 source_actor_entity_id 引用已经确定的同库来源人物，并返回实际来源人物 ID；名字改变只成为本次称呼，不改写旧内容。内容数据携带 owner 复合外键，阻止跨库引用。

一项原子写入使用连续 `change_seq`。`component_revision` 的有效范围为 `[valid_from_seq, valid_to_seq)`；内容行不改写，关闭旧版本后追加新版本。`change_set.is_sealed` 防止提交后给历史内容补写子项。`semantic_rule` 同样封存，其角色数量、目标种类及含义必须先登记。

原文存为 `material.inline_bytes`，片段使用 UTF-8 **字节**半开区间 `[byte_start, byte_end)`。`acquisition` 记录获取身份、实际来源人物和原文日期；原文日期未知时为空。`component_evidence` 把确定内容版本连到片段和获取记录。原文接口按 owner 与 material_id 定向读取，不读取任意本地路径。

## 3. 年龄与时间

V2 的 `biographical_claim` 保存某人的年龄断言、出生日期、经历年龄或原文阶段表述，并固定依据成分版本。`temporal_projection` 保存原始时间词、可解析起止日期、依据及 `calendar-v1`，不会用导入时间补发生日期。

后端把“某日 N 周岁”换算为生日区间，多项依据取交集，无交集返回 conflict。未说明周岁口径的断言返回显式假设。闰日生日采用非闰年 3 月 1 日达到下一周岁的工程口径。童年 0–11、青少年 12–17、成年 18+ 为展示分组，范围跨界返回 mixed。阶段窗口保留起止各自的最早与最晚日期。

年龄和阶段必须来自明确断言；动作主体不自动成为时间词中年龄的主体。只有“八岁那年”但没有明确年龄承载者时保留原词，不给动作参与者猜年龄。同条记忆中有明确本人年龄断言时，可结合既有生日范围推事件日期，并说明未确定周岁口径的假设。别人的年龄依据按其 entity_id 计算；只有主体参与的成分才使用主体出生范围给出经历年龄。模型不负责日历运算，阶段不直接决定核心性或人格。

## 4. 核心记忆与人格线索

`personality_revision` 保存原文快照、生成模型及文件哈希、Prompt 版本、输入摘要、已处理游标、批次完整状态和封存标记。每批最多 8 个新增／改版的主体相关成分；后端保留上一版被采用项目的原文依据，连同本批内容让模型重新核对。按真实游标继续读取，覆盖中间记录；模型仍只保留有限项自我认识，不声称摘要包含全部内容。

模型只选择原文句子编号。明确自述由后端复制原句；跨经历倾向必须标 hypothesis，至少来自两个不同原始材料哈希。核心候选要同时指向过去经历句与当下持续意义句，两句必须能追溯同份材料。模型判断仍可能漏选或理解错误，结构校验不是心理学正确性证明。

`personality_item` 保存自述／倾向／核心候选；核心候选另存 event_quote 与 meaning_quote。`personality_evidence` 固定成分版本。提交时检查上一版未被替换、来源仍有效、提交前完整性视图为空，再封存整版；不能晚加项目或依据。来源变化时读取返回 stale_evidence，重新整理从有效来源重建。生涯资料按同一来源快照读取；生日范围或冲突状态改变时重扫历史材料。前端来源链接使用该版记录的历史快照。

## 5. 召回、使用与向量

`embedding_space` 固定实际模型文件、768 维、float32 小端、mean pooling、L2 与 cosine。`embedding_profile` 存编码前缀、投影定义、上下文与运行时版本；模型哈希没有对应 profile 时明确拒绝。当前配置来自实测的 Elya EmbeddingGemma，查询与文档都使用这一空间。

每条 `component_embedding` 保存实际输入材料、内容版本及所有已展开依赖。模型在写事务之外运行，写入前再次核对依赖。SQLite 内部的 `her_cosine` 计算距离，SQL 完成过滤、排序和 LIMIT；没有向前端或业务内存加载全候选库。

召回采用 `semantic-band-use-and-event-date-v1`：语义相似度近邻组优先，组内考虑确认使用次数、已知且不在未来的发生时间、上次使用与精确相似度。查询返回候选，不能据最近邻断言答案已被支持。喜恶方向保留关系谓词和否定；相似度不等于 -1 到 +1 的喜爱程度。

使用接口只登记调用方确认使用的内容版本。同一 operation_key 返回已有结果；相同 namespace/event_key/成分版本不能重复累计。内容、向量不因此改写。计算状态可另存有版本算法输出，但当前没有经校准的神经强度或主观鲜明度函数，返回 `strength_status=not_computed`；这与召回已使用真实次数排序并不矛盾。

## 6. 作业与执行

`processing_job` 保存输入身份、请求摘要、原文材料、Prompt／模型溯源、进度、结果和失败信息。C++ 后台工作线程串行领取持久任务；HTTP 线程负责提交和查询。提取框架先由独立的 memory.verify Prompt 核对人物方向、否定、时间性质与原文支持；未通过的候选留在作业未解析清单，只有通过者进入内容写入。这一模型检查并不构成语义无误的保证。原文处理可能 completed、partial 或 failed，partial 必须列出未解析部分及已保存记忆。

数据库进程锁在任务恢复之前获取，防止两个进程同时恢复同库。上次运行未完成的任务标记 processing_interrupted，不静默重跑。尚未领取任务时的写锁竞争属于队列调度；模型工作失败不会自动重试。队列或失败持久化出现致命错误时就绪探针失败，拒绝新模型作业。同库写语句和显式写事务在 C++ 接入层统一排队；只读查询并发，模型推理不持有写事务。门闩随未提交事务和 SQLite 句柄释放，不以忙重试模拟可靠性。服务另保留空闲连接，避免最后连接关闭与新连接打开时的 WAL 清理竞争。

## 7. Schema 演进与门禁

初始基线：[memory-tables.sql](memory-tables.sql)。连续迁移：[V2](../../src/database/migrations/002_memory_service.sql)、[V3](../../src/database/migrations/003_memory_runtime.sql)、[V4](../../src/database/migrations/004_extraction_contract.sql)、[V5](../../src/database/migrations/005_semantic_verification.sql)、[V6](../../src/database/migrations/006_source_role_contract.sql)、[V7](../../src/database/migrations/007_reasoning_budgets.sql)。V4–V7 演进模型契约和逐步骤预算；当前结构整理为 2048 token 思考预算、4096 token 总输出上限，逐项复核为 768 / 3072，识别与人格整理关闭思考。预算和开关均从 Prompt 读取。新库依次执行 V1→V2→V3→V4→V5→V6→V7；已有库只在明确的 `--migrate-schema` 命令下升级，普通启动只检查，不自动改表。当前服务仅接受 V7，没有历史协议或资料搬运兼容层。

发现错误记忆可通过带 operation_key 和 reason 的 retire 接口关闭整条记忆的当前有效期；它退出当前召回、时间线及人格新输入，原文和旧快照保留。已生成人格依赖因此变旧时明确返回 stale_evidence。

`python3 docs/design/memory-tables.check.py` 的 31 项门禁保留 V1 内容不变量，最后应用连续迁移并检查外键、完整性及 Prompt 记录。写入方提交前执行 `SELECT * FROM integrity_violation`，结果必须为空。原始运行数据库不提交。实际验证范围与已知限制在开发计划中记录。

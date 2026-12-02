# 记忆库物理表与持久化约束

日期：2026-12-02。当前服务使用 SQLite 3.54.1、Schema V8；初始基线 35 张表，V2 增加 7 张，V3 调整人格版本与种入已实测契约，共 42 张 STRICT 表。内容语义见[修订设计](memory-tables-revised.md)，实现与验证见[开发计划](../development/backend-plan.md)。

## 1. 表按职责分组

| 职责 | 表 |
| --- | --- |
| 拥有者、身份、内容范围与版本 | subject、change_set、entity、memory、occurrence_binding、memory_component、component_revision |
| 语义规则与测量尺度 | semantic_rule、semantic_rule_slot、scale |
| 类型化载荷 | component_entity_ref、component_symbol、time_value、time_relative、place_value、place_spatial_relation、component_event_time、component_event_place、component_sensation、component_sensation_attribute、component_feeling、component_perspective、component_source_belief、component_target |
| 原始材料与出处 | material、material_fragment、acquisition、component_evidence |
| 报告与使用状态 | component_state_report、component_activation、component_state_revision |
| 模型表示与依赖 | embedding_space、embedding_profile、component_embedding、embedding_dependency |
| 任务、生涯及已存派生记录 | Prompt、processing_job、biographical_claim、temporal_projection、personality_revision、personality_item、personality_evidence |

当前 API 接收调用方已经整理好的 source 与 relations，由后端建立实体身份、成分版本、原文位置及向量索引任务。上游不需要提交数据库表或生成主键。接口和身份引用格式见[通用结构化 API](../api/structured-memory.md)。本服务不提供自动提取；其他已定义载荷尚未全部接入公开写入入口，不会丢弃不支持字段后返回成功。

## 2. 内容与来源

`subject.self_entity_id` 在库级指认记忆拥有者。“我”按实际陈述者绑定；他人的资料仍属于库内可被记住的人。相同名字不会自动合并人物；自动导入 API 也允许调用方用 source_actor_entity_id 引用已经确定的同库来源人物，并返回实际来源人物 ID；名字改变只成为本次称呼，不改写旧内容。内容数据携带 owner 复合外键，阻止跨库引用。

一项原子写入使用连续 `change_seq`。`component_revision` 的有效范围为 `[valid_from_seq, valid_to_seq)`；内容行不改写，关闭旧版本后追加新版本。`change_set.is_sealed` 防止提交后给历史内容补写子项。`semantic_rule` 同样封存，其角色数量、目标种类及含义必须先登记。

原文存为 `material.inline_bytes`，片段使用 UTF-8 **字节**半开区间 `[byte_start, byte_end)`。`acquisition` 记录获取身份、实际来源人物和原文日期；原文日期未知时为空。`component_evidence` 把确定内容版本连到片段和获取记录。原文接口按 owner 与 material_id 定向读取，不读取任意本地路径。

## 3. 年龄与时间

V2 的 `biographical_claim` 保存某人的年龄断言、出生日期、经历年龄或原文阶段表述，并固定依据成分版本。`temporal_projection` 保存原始时间词、可解析起止日期、依据及 `calendar-v1`，不会用导入时间补发生日期。

后端把“某日 N 周岁”换算为生日区间，多项依据取交集，无交集返回 conflict。未说明周岁口径的断言返回显式假设。闰日生日采用非闰年 3 月 1 日达到下一周岁的工程口径。童年 0–11、青少年 12–17、成年 18+ 为展示分组，范围跨界返回 mixed。阶段窗口保留起止各自的最早与最晚日期。

年龄和阶段必须来自明确断言；动作主体不自动成为时间词中年龄的主体。只有“八岁那年”但没有明确年龄承载者时保留原词，不给动作参与者猜年龄。同条记忆中有明确本人年龄断言时，可结合既有生日范围推事件日期，并说明未确定周岁口径的假设。别人的年龄依据按其 entity_id 计算；只有主体参与的成分才使用主体出生范围给出经历年龄。模型不负责日历运算，阶段不直接决定核心性或人格。

## 4. 已存人格与核心记录

人格生成属于调用方。本服务已经移除 Prompt 执行器、聊天模型进程和人格生成作业；已有 personality_revision / item / evidence 仍可读取，保存的来源引用和旧版本不因此改写。

这些记录中已有的模型／Prompt 标识是历史出处，不代表当前服务具有模型生成能力。现有封存与来源变旧检查继续生效；本次结构化记忆写入接口不生成这些记录，也不把童年标签直接升级成人格。

## 5. 召回、使用与向量

`embedding_space` 登记实际模型、维度及编码要求。当前已验证配置为 768 维、float32 小端、mean pooling、L2 与 cosine。`embedding_profile` 存编码前缀、投影定义、上下文与运行时版本；模型哈希没有对应 profile 时明确拒绝。部署配置直接指定运行时、模型文件和 profile_id，与调用方应用无关；查询与文档必须使用同一空间。程序校验实际模型哈希、维度及上下文与 profile 匹配，不按应用名选择模型。

每条 `component_embedding` 保存实际输入材料、内容版本及所有已展开依赖。模型在写事务之外运行，写入前再次核对依赖。SQLite 内部的 `her_cosine` 计算距离，SQL 完成过滤、排序和 LIMIT；没有向前端或业务内存加载全候选库。

召回采用 `semantic-band-use-and-event-date-v1`：语义相似度近邻组优先，组内考虑确认使用次数、已知且不在未来的发生时间、上次使用与精确相似度。查询返回候选，不能据最近邻断言答案已被支持。喜恶方向保留关系谓词和否定；相似度不等于 -1 到 +1 的喜爱程度。

使用接口只登记调用方确认使用的内容版本。同一 operation_key 返回已有结果；相同 namespace/event_key/成分版本不能重复累计。内容、向量不因此改写。计算状态可另存有版本算法输出，但当前没有经校准的神经强度或主观鲜明度函数，返回 `strength_status=not_computed`；这与召回已使用真实次数排序并不矛盾。

## 6. 结构化写入和索引任务

`processing_job` 的新执行类型只有 embedding，target_memory_id 以 owner 复合外键指向已经保存的记忆。原文、来源、结构化内容和该索引任务一起提交；写入接口返回内容身份和任务身份，调用方不必再次请求服务完成插入。

后端工作线程只做确定性的生涯／时间注记和本地向量索引。索引成功、失败与内容已保存状态分开，失败不会假造向量或重插内容。后台不调用聊天接口，不做语义提取或模型复核。

同库写语句及写事务统一排队，只读并发，向量计算在内容写事务之外。进程锁保护同库工作线程和 Schema 维护。重启后未完成的索引任务明确标记中断；V8 取消尚未执行完的旧生成作业，保留已完成记录和原文。

## 7. Schema 演进与门禁

初始基线：[memory-tables.sql](memory-tables.sql)。连续迁移：[V2](../../src/database/migrations/002_memory_service.sql)、[V3](../../src/database/migrations/003_memory_runtime.sql)、[V4](../../src/database/migrations/004_extraction_contract.sql)、[V5](../../src/database/migrations/005_semantic_verification.sql)、[V6](../../src/database/migrations/006_source_role_contract.sql)、[V7](../../src/database/migrations/007_reasoning_budgets.sql)、[V8](../../src/database/migrations/008_structured_memory_api.sql)。V2–V7 中的生成设置作为历史记录保留；V8 把执行边界改为结构化 API 写入与向量索引。当前代码另提供 `memory.extract` 的按版本只读接口，由调用方执行；候选尚未实测和种入，见[项目提示词](../prompts/README.md)。服务不执行任何 Prompt。新库依次执行 V1→V2→V3→V4→V5→V6→V7→V8；已有库只在明确的 `--migrate-schema` 命令下升级，普通启动只检查，不自动改表。当前服务仅接受 V8，没有历史协议或资料搬运兼容层。

发现错误记忆可通过带 operation_key 和 reason 的 retire 接口关闭整条记忆的当前有效期；它退出当前召回、时间线及人格新输入，原文和旧快照保留。已生成人格依赖因此变旧时明确返回 stale_evidence。

`python3 docs/design/memory-tables.check.py` 的 31 项门禁保留 V1 内容不变量，最后应用连续迁移并检查外键、完整性及 Prompt 记录。写入方提交前执行 `SELECT * FROM integrity_violation`，结果必须为空。原始运行数据库不提交。实际验证范围与已知限制在开发计划中记录。

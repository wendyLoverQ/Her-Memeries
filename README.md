# Her-Memeries

研究并模拟人脑记忆的形成、组织、提取、更新和遗忘机制。

## 本地记忆服务

C++20 后端负责原文、类型化内容、年龄日历运算、真实向量召回和有来源的人格整理；React 前端提供记忆图谱、错误记忆标记、原文查看、生命时间线、年龄依据、核心候选和处理记录。没有交互式记忆命令行。

原文进入后端持久队列，Qwen 3.5 9B 先识别完整表达，再整理必要角色。后台额外核对候选的原文支持、人物方向和时间性质，再检查字段与引用后保存；EmbeddingGemma 300M 生成真实 768 维向量。资料不足或校验失败会在处理记录中显示；模型结构合法不代表所有语义都正确。复杂材料的本地解析和逐项核对需要分钟级后台处理。

年龄推导返回生日范围、冲突或未知。童年／青少年是展示分组，不能独自证明人格。人格页保存带版本和依据的自述／假说，核心候选同时保留过去经历及它延续至今的原文联系。

### 构建与启动

需要 C++20、CMake 3.28+、Ninja、OpenSSL 3+、Node.js 与 npm。CMake 固定 C++ 依赖版本和归档 SHA；前端以 `web/package-lock.json` 固定依赖。

```bash
cmake --preset debug
cmake --build --preset debug
npm ci --prefix web
npm run build --prefix web
```

根据 `.env.example` 配置绝对路径。程序只读进程环境变量；在仓库根目录加载自己的 `.env.local` 后启动：

```bash
set -a
source .env.local
set +a
# 仅新建空库执行一次：
./build/debug/her_memeries_server --initialize-schema
./build/debug/her_memeries_server
```

默认访问 [本地记忆服务](http://127.0.0.1:8080)。`HER_MEMERIES_WEB_ROOT` 指向 `web/dist`，C++ 服务同时提供网页和 API；无需另外启动前端应用。停止使用 Ctrl+C：服务停止接收 HTTP，后台完成当前处理并退出，随后结束自己启动的模型子进程。

普通启动检查现有 Schema，不自动升级。已有服务库在停止服务并确认目标后使用 `--migrate-schema`；`--check-schema` 检查版本与完整性。它们是数据库维护命令。旧 PostgreSQL 配置和旧草案数据不提供兼容、转换或导入。

`HER_LOCAL_AI_SETTINGS_PATH`、`HER_LOCAL_AI_RESOURCE_ROOT` 复用 Elya 的实际聊天与向量模型配置／资源；`HER_MEMERIES_RUNTIME_DIR` 保存本服务模型日志。没有配置模型时数据读取、年龄计算可用，模型接口明确拒绝请求。现有 Elya 数据库不属于本服务持久层。

### 数据与运行契约

- SQLite 3.54.1、WAL、外键、STRICT 表；当前 42 张表。初始基线与连续迁移由服务显式执行，原始数据库不入库。
- 库级 self 身份、成分版本、来源、使用记录与向量依赖分开保存；历史快照不会自动跟随新内容。
- 使用只有调用方确认后才登记；检索候选、打开图谱不会冒充成功使用。重复事件受幂等键约束。
- `/health/live` 检查进程；`/health/ready` 同时检查数据库和后台队列。部分完成和失败均有可查询原因，不自动重跑模型任务。
- 列表有实际分页，向量相似度与过滤排序在 SQLite 查询侧完成；当前为精确扫描，未验证大规模性能。

最小门禁：

```bash
python3 docs/design/memory-tables.check.py
cmake --build --preset debug
npm run build --prefix web
```

[物理设计](docs/design/memory-tables.md)说明表与提交约束；[开发计划](docs/development/backend-plan.md)记录接口、实现和真实验证范围；[机制证据](docs/research/lifespan-self-and-retrieval.md)区分实验依据与工程策略。五感等全部类型的自动提取、神经强度标定、完整非陈述性记忆仍不属于已经验证的能力。

## 研究进展

先从原始生物实验提取记忆的构成、可区分状态和变化机制，再据此选择功能抽象并推导字段。旧 v1／v2 分类和结构的实施结论已撤回，保留作为历史工程草案。

当前已形成[人类记忆机制的全范围综合](docs/research/human-memory-mechanism-synthesis.md)。当前内容入口以[一条记忆的定义与内容字段](docs/design/memory-definition.md)为准：拥有者为“我”，人物、行动、状态、关系、五感等核心构成分别展开。设计不以既有系统或计算模型为骨架；历史模型参考选择已撤回。内容定义是工程提案；部分载荷已接入服务，完整类型与生物机制未获验证。全范围综合不代表穷尽所有机制；旧通用成分与经历内容草案不作为全局契约。

历史文档中的 Python 3.12、NumPy/PyTorch 和 FastAPI/Pydantic 记录不再作为当前主语言与服务框架的实施依据。工程表示与生物学证据仍须分开。

2026-12-01 另按选文前写定的协议做了一轮独立选读：[一条记忆的定义：百篇选读](docs/research/memory-definition-reading/README.md)。选文只按领域配额与全文可得性，不以任何既有字段清单为依据或提取框架。已读 66 篇，每篇一份带逐字引文的阅读记录，引文全部经程序比对全文通过。[成分证据表](docs/research/memory-definition-reading/02-evidence-by-domain.md)逐项列出各实验区分出的可分离、绑定、可单独改变的成分，[定义](docs/research/memory-definition-reading/03-definition.md)据此写成：一条记忆是对一次经历保留下来的一组可分别提取、分别丢失、分别改变的成分，加上可以独立于内容变化的状态属性。该定义与上面的字段表尚未对齐：字段表中的行动、状态、条件、目标在这批实验中没有区分证据；记忆强度、精度、主观状态等有证据的成分字段表尚未表达。J、K、L、M、N 五个领域未读，定义不回答遗忘、巩固、社会记忆、事件分段与非陈述性记忆的问题。

定义是一句话：一条记忆是一组点之间的线，每根线有自己的状态，线索激活一部分、线把其余补全，每次补全同时也是一次编码。它已落成[记忆库表设计](docs/design/memory-tables.md)：点是 `entity`，线是各类成分行，每根线的状态由 `component_state_report` 逐行记录；SQLite STRICT 基线 35 表，加模型服务的 7 表，通过连续迁移接入 C++ 服务。

## 资料

- [一条记忆的定义：百篇选读](docs/research/memory-definition-reading/README.md)：选文前写定的协议、100 篇清单、66 篇阅读记录、成分证据表与据证据写成的定义；未读 34 篇。
- [记忆库表设计](docs/design/memory-tables.md)：42 张表的分组、约束与执行机制；[DDL](docs/design/memory-tables.sql) 与[检查脚本](docs/design/memory-tables.check.py)；已接入服务，范围见开发计划。
- [人类记忆研究范围与证据要求](docs/research/human-memory-study-plan.md)：以“她”的人类式记忆为主线；先查清构成、主体、来源、情绪、关系与动态机制，再推导字段。
- [人类记忆机制的全范围综合](docs/research/human-memory-mechanism-synthesis.md)：构成、状态、关系与过程的跨研究结论；区分一致证据、争议和具体缺口。
- [一条记忆的定义与内容字段](docs/design/memory-definition.md)：当前内容入口；以“我”为拥有者，逐项定义人物、对象、行动、状态、概念、关系、时空、五感、体验及来源，不以宽泛字段代替具体结构。
- [历史功能模型比较](docs/research/human-memory-functional-model-comparison.md)：已读模型的变量、过程与遗漏；原参考选择已撤回，不作为当前底座的设计起点。
- [人类记忆能力、主体与来源证据](docs/research/human-memory-systems-self-source.md)：15 篇人类原始研究的任务、结果、反证与读取边界；完整机制研究仍在进行。
- [情绪、动机与社会关系证据](docs/research/human-memory-emotion-motivation-social.md)：13 篇人类原始研究；区分内容与来源、编码与提取、互动结果与关系认识，保留不显著结果和读取边界。
- [内容绑定、持存与延迟变化](docs/research/human-memory-binding-consolidation.md)：12 篇人类原始研究的局部分析；比较人物角色、时间地点、离线加工和远期记忆，保留反证及正式更正事项。
- [线索检索、竞争与控制](docs/research/human-memory-retrieval-control.md)：八篇正文研究与两篇读取受限研究；比较内容／背景恢复、当前目标、抑制与替代思考，保留重分析及失败复现质疑。
- [记忆更新、再巩固与遗忘边界](docs/research/human-memory-updating-reconsolidation.md)：比较旧内容保留、后见侵入、来源误认及恐惧反应，保留直接与边界复现失败的解释限制。
- [连续思考与语言生成](docs/research/human-memory-thought-generation.md)：自发思考、临床损伤、自然对话、理解预测及模型反证；不将整词神经对齐当作词元思考的证明。
- [生物学记忆提取](docs/research/biological-memory-extraction.md)：先提取原始实验中的构成、状态、关系与过程；17 篇正文任务及关键结果、2 篇阅读受限研究，另核对官方更正。
- [原始实验内容提取](docs/research/episodic-content-extraction.md)：对象身份、参与角色、位置、时间顺序和间隔，逐项保留原文范围与推断边界。
- [局部经历内容草案](docs/design/episodic-content-contract.md)：过早收窄范围的工程草案，保留供追溯，不作为全局契约或实施依据。
- [已撤回的字段草案](docs/design/mechanism-derived-fields.md)：缺少具体的时间、地点、人物与关系结构；保留供追溯，不作为实施依据。
- [历史 Python 技术选型](docs/design/technical-selection.md)：保留旧技术栈、取舍和规模边界供追溯；当前工程选型以本文“工程”节为准，旧内容模型不作为实施依据。
- [历史内容草案 v2](docs/design/memory-content-v2.md)：原分类、粒度与实施结论已撤回，供追溯。
- [历史字段与枚举 v2](docs/design/memory-field-types-v2.md)：173 个旧字段及 18 组旧枚举；不作为生物提取的起点。
- [历史内容 SQL v2](docs/design/memory-content-v2.sql)：未执行；不作为当前迁移或建表方案。
- [历史拆分例子](docs/design/memory-content-v2.examples.json)：人工编写的旧草案例子，非提取器结果，非生物模型验证。
- [历史数据草案 v1](docs/design/data-model.md)：保留供比较，实施结论已撤回。
- [历史 SQL v1](docs/design/data-model.sql)：保留供比较，不作为当前内容实施依据。
- [人脑记忆文献证据](docs/research/biological-memory-evidence.md)：记忆形态、组织、召回与生成机制，区分实验结果、理论解释和工程假设。
- [核心文献阅读目录](docs/research/reading-list.md)：45 篇书目，35 篇核心优先；逐篇列明期刊、研究价值和实际阅读范围。
- [结构化来源登记](docs/research/neuroscience-sources.json)：真实书目、DOI、摘要及来源。
- [LLM 记忆系统源码调研](docs/research/llm-memory-systems.md)：历史参考，覆盖六套开源实现。
- [旧数据结构与架构草案](docs/design/architecture-draft.md)：历史资料，不作为当前内容实施依据。
- [旧 SQL 结构草案](docs/design/data-structures-draft.sql)：历史资料，不作为实施契约。
- [旧 C# 结构草案](docs/design/data-structures-draft.cs)：历史结构资料，未经编译，不作为当前 C++ 工程契约。

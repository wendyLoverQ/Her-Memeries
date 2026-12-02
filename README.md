# Her-Memeries

研究并模拟人脑记忆的形成、组织、提取、更新和遗忘机制。

## 通用记忆服务

Her-Memeries 是独立的结构化记忆后端。调用方在自己的应用中用大模型处理原文，再通过一次 API 写入结构化内容；本服务负责校验、身份与关系绑定、事务存储、时间／年龄计算、本地向量索引和检索。服务没有聊天模型，不会提取、改写或用另一次生成请求复核原文。

Elya 是一个接入示例，不是唯一客户端。外部身份使用通用 `namespace/key`，代码不识别任何特定应用的角色格式，也不读取调用方数据库或配置文件。完整请求示例见[结构化记忆 API](docs/api/structured-memory.md)。

提取提示词和输出契约属于[本项目资产](docs/prompts/README.md)，由调用方执行一次聊天模型调用。服务已实现按版本读取数据库 Prompt 的接口；当前 v1 仍为未实测、未发布候选，读取时明确报未发布，不返回旧流程提示词。

例如，用户说“我喜欢吃苹果”：调用方提交原文、用户身份和“喜欢吃—苹果”的关系。记忆可以属于角色的记忆库，但关系主体仍是说话用户，后端不会把用户的喜好改成角色自己的。

前端提供记忆图谱、时间线、原文追溯、索引状态和错误标记；它不提供原文自动提取或人格生成。已有的人格／核心记录可查看，但生成和应用由调用方负责。

### 构建与运行

需要 C++20、CMake 3.28+、Ninja、OpenSSL 3+、Node.js 与 npm。

```bash
cmake --preset debug
cmake --build --preset debug
npm ci --prefix web
npm run build --prefix web
```

按 `.env.example` 设置数据库、网页目录和向量配置的绝对路径。程序只读进程环境变量，不自动加载 dotenv：

```bash
set -a
source .env.local
set +a
# 仅新建空库执行一次：
./build/debug/her_memeries_server --initialize-schema
./build/debug/her_memeries_server
```

默认访问 [本地界面](http://127.0.0.1:8080)。同一 C++ 服务提供 API 和 `web/dist` 静态资源；停止使用 Ctrl+C。普通启动检查 Schema，已有库仅由明确的 `--migrate-schema` 命令升级；`--check-schema` 检查结构版本、外键和完整性。

### 独立向量配置

使用 `HER_EMBEDDING_CONFIG_PATH` 指向本服务自己的配置文件，格式见 [embedding-config.example.json](embedding-config.example.json)。配置包括运行时路径、模型文件路径、模型标识、profile_id、维度、上下文长度与 CPU 线程数。路径可指向任何已有资源位置；本机复用已有的模型文件不构成应用依赖。

当前已验证的本地编码方案为 EmbeddingGemma 300M、768 维、mean pooling、L2 与 cosine。程序核对配置选择的 profile、实际模型文件哈希、维度及上下文，避免混用不同表示。服务不需要调用方提供聊天模型地址、密钥或生成参数。

### 存储与边界

- SQLite 3.54.1、WAL、STRICT 表，当前 Schema V8。原文、结构化内容、来源和索引任务在一次事务保存。
- 内容保存成功立即返回 memory_id，向量索引状态单独报告；后台只运行确定性注记和本地向量编码，失败不会伪造向量或重插内容。
- 库拥有者与被记住的人不同；同一外部身份在库内复用，名称不用于跨记忆自动合并人物。
- 查询返回可追溯候选。表达性质、否定与人物可过滤；相似度不能代替事实、好感度或记忆强度。
- 调用方实际使用内容后登记 use，相同事件只计一次；读取图谱和搜索不自动加深。
- 原文自动提取 `/ingest` 和人格生成 `/reflect` 已移除，不保留旧执行链。历史资料保留供审计，不代表服务仍有生成能力。

现有门禁：

```bash
python3 docs/design/memory-tables.check.py
cmake --build --preset debug
npm run check --prefix web
```

[物理设计](docs/design/memory-tables.md)、[开发计划与验证](docs/development/backend-plan.md)和[机制证据](docs/research/lifespan-self-and-retrieval.md)区分数据契约、工程选择与研究边界。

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

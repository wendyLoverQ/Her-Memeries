# 通用结构化记忆 API

当前契约：原文由**调用方**的大模型处理。调用方把结构化结果、原文和来源上下文一次提交给本服务；本服务不调用聊天模型、不提取原文、不进行模型复核。前端是查看和核查数据的工具。

Elya 只是下文的接入示例；接口不限定客户端应用、角色系统或外部身份命名空间。

## 项目维护的提取提示词

Her-Memeries 负责维护调用方提取提示词和输出契约，调用方用自己的聊天模型执行一次。版本说明、候选内容和接入顺序见[项目提示词](../prompts/README.md)。正式配置读取接口为 `GET /v1/prompts/memory.extract/{version}`，返回 Prompt 表中指定版本的 System Prompt、User Prompt 模板、输出 JSON Schema 和生成预算；它不会调用模型。

**当前候选 v1 未完成真实模型实测，尚未发布。** 读取未发布版本返回 HTTP 404、`prompt_not_published`，不会回退旧三步流程或内置提示词。模型输出 `relations: []` 时，调用方跳过写入；下方写入接口仍要求至少一条关系。

## 1. 先明确记忆属于谁

Elya 在接入时用稳定的 `external_key` 创建／取得一个记忆库，例如 `elya:character:<角色ID>:<记忆范围ID>`。同一 external_key 重复请求返回同一库；使用结果里的 owner_id 调用后续接口。角色间是否共享记忆、不同会话是否属于同一记忆范围，由 Elya 明确指定，本服务不猜。

```http
POST /v1/stores
Content-Type: application/json

{"external_key":"elya:character:demo:main","display_name":"艾莉娅"}
```

记忆库拥有者与原文说话人是两件事。用户对 Elya 说“我喜欢吃苹果”，表示 **Elya 记住用户喜欢苹果**，不能把这个喜好写成 Elya 自己的。

## 2. 一次写入

```http
POST /v1/stores/{owner_id}/memories
Content-Type: application/json
```

以下 `source` 和 `operation_key` 由 Elya 的程序附加；大模型只需要提供少量 `relations`。命名空间、外部用户 ID、消息 ID 和数据库版本不需要大模型编造。

```json
{
  "operation_key": "conversation-1:message-8:memory-1",
  "source": {
    "text": "我喜欢吃苹果。",
    "author": "用户",
    "actor_identity": {"namespace": "elya.user", "key": "user-1"},
    "namespace": "elya.message",
    "key": "conversation-1:message-8",
    "authored_on": null
  },
  "relations": [
    {
      "predicate": "喜欢吃",
      "actor": "@source_author",
      "object": {"kind": "object", "label": "苹果"},
      "negated": false,
      "modality": "asserted",
      "evidence": [{"quote": "我喜欢吃苹果。"}]
    }
  ]
}
```

字段约定：

| 字段 | 含义 |
| --- | --- |
| operation_key | 本次逻辑写入的稳定标识。同键同内容返回同一记忆与索引任务；同键不同内容返回 409 |
| source.text | 完整原文，必须保留 |
| source.author | 原文说话人的称呼；仅当说话人就是库拥有者时用 `@self` |
| source.actor_identity | 可选的外部身份 `{namespace,key}`，后端在本库按唯一身份定位或创建人物；推荐用 Elya 已有的稳定用户／人物 ID |
| source.actor_entity_id | 也可直接使用本库已有人物 ID；不能与 actor_identity 同时传 |
| source.authored_on | 可选完整原文日期，未知填 null 或省略；不会用服务接收时间补齐。剧情时间与现实消息时间不一致时，Elya 应在关系的 time 中明确提供正确语境 |
| source.namespace / key | 可选的来源通道和消息标识；未提供时使用 structured_api 与 operation_key |
| relations | 至少一个已结构化的关系，不接收仅有原文的写入 |
| predicate | 关系或动作的肯定式名称，例如喜欢吃、年龄、收到 |
| actor | 必填的关系主体；明确未知时可以为 null |
| object / sender / recipient / reporter / place | 可选角色，未出现的角色省略；明确未知时可为 null |
| value / time | 可选字符串取值和时间表达；没有依据就省略或置 null，不由服务补写故事 |
| negated | 必填布尔值，是否否定这个关系 |
| modality | 必填：asserted、reported、planned、imagined、conditional、undetermined |
| evidence | 非空原文引文列表。quote 必须在 source.text 中逐字存在；重复出现而无法唯一定位时，由调用方提供 UTF-8 byte_start，不要求大模型计算字节位置 |

角色引用支持：

- `"@source_author"`：本段实际说话人。
- `"@owner"`：记忆库拥有者。两者只有在本人自述时才是同一个人。
- `{"entity_id":"已知本库实体ID"}`：引用已有身份，可附 kind 和当次 label。
- `{"kind":"person","identity":{"namespace":"elya.character","key":"人物ID"},"label":"称呼"}`：按外部稳定身份复用；kind 必填，label 可选。
- `{"kind":"object","label":"苹果"}`：本条记忆中的新提及；kind 为 person/object/place/concept。相同请求中的相同提及可以复用，需要区分同名对象时显式给不同 ref；不会按名字跨记忆自动合并身份。

相同来源 namespace/key 可以支撑多条记忆；原文、来源人物和原文日期一致时复用获取记录，冲突返回 409。原文被编辑时，来源 key 应包含修订标识，不能覆盖旧原文。

服务按身份、类型、角色数量、原文片段和库归属校验。它不证明自然语言语义一定正确，不会再调用大模型修改调用方提交的内容。

## 3. 保存与索引

HTTP 201 表示原文、实体引用、关系成分、内容版本、出处和持久索引任务已在同一事务提交。返回 memory_id、source_actor_entity_id、index_job_id、index_status，以及 change_seq。幂等重放返回 HTTP 200。

后端工作线程完成确定性的时间／年龄注记及本地向量编码。索引完成前，记忆正文已经可以读取；索引失败保留明确错误，不生成假向量，不重新插入内容，也不调用聊天模型兜底。

```http
GET /v1/stores/{owner_id}/jobs/{index_job_id}
GET /v1/stores/{owner_id}/memories/{memory_id}
GET /v1/stores/{owner_id}/graph?memory_id={memory_id}
```

索引失败可在修正资源配置后显式请求 `POST /v1/stores/{owner_id}/memories/{memory_id}/index`，请求体为新的稳定 operation_key。它只重建索引，不重插内容；相同请求幂等，已有的有效向量直接复用。后台不会自动重试失败任务。

## 4. 调用方取出与使用（Elya 示例）

Elya 查询相关记忆时，可直接传已知外部人物身份，避免把用户的喜好当成角色自己的。

```http
POST /v1/stores/{owner_id}/search
Content-Type: application/json

{
  "query": "喜欢吃什么水果",
  "entity_identity": {"namespace": "elya.user", "key": "user-1"},
  "modality": "asserted",
  "negated": false,
  "limit": 8
}
```

返回带成分版本、原文出处及相似度的候选。Elya 在自己的对话流程使用这些资料；向量相近不等于已经有充分依据回答。

实际采用了哪个成分后，Elya 再用稳定事件身份调用 uses 登记。同一事件不能重复计入；单纯搜索、打开页面不视为使用。

```http
POST /v1/stores/{owner_id}/uses
Content-Type: application/json

{
  "operation_key": "conversation-1:reply-9:use",
  "namespace": "elya.reply",
  "event_key": "conversation-1:reply-9",
  "components": [{"component_id":"返回的成分ID","component_revision":1}]
}
```

## 5. 当前边界

这是独立、通用的记忆后端；Elya 和其他应用均可按同一契约接入。本次没有修改 Elya 源码，也没有声称 Elya 已经实际接入。当前监听本机回环地址，owner 约束是数据作用域，不是公网多租户认证方案。

原 `/ingest` 原文自动提取和 `/reflect` 人格生成入口已经移除，不保留旧调用链。已有的人格与核心记录仍可查询和追溯，但本服务不再生成它们。提取提示词及其输出契约由本项目维护；聊天模型的选型、密钥和执行由调用方负责，提取按一次模型调用设计。本地向量编码使用独立的 embedding 配置，模型文件可以复用已有资源，不读取任何调用方应用的配置文件。

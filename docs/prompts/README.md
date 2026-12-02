# 调用方记忆提取提示词

Her-Memeries 维护记忆提取的 System Prompt、User Prompt 模板和输出 JSON Schema，调用方使用自己的聊天模型执行一次，再把结构化关系和原文提交到记忆 API。提示词归本项目；模型执行归调用方。

## 当前状态

[memory.extract v1 候选](memory.extract.v1.candidate.json) 已纳入项目，包含完整 Prompt 记录的候选字段。**尚未经过真实聊天模型实测、未发布，也没有写入运行数据库。** `status` 是候选文件的审查状态，不是新增数据库字段。`OutputSchemaJson` 在候选中保存为 JSON 对象，发布时序列化为 Prompt 表的文本列。

项目的正式配置来源仍是数据库 `Prompt(SourceKey, Version)`。候选文件不参与构建或运行时加载；代码不内置提示词，也不会找不到正式版本时改读候选。当前 V8 迁移只含旧流程的 Prompt；旧 `memory.identify`、`memory.structure`、`memory.verify` 不能替代本候选。

新内容遵守项目 AGENTS.md 第六节：先用真实适用数据和已有测试接口实测，报告结果并得到确认，再通过连续迁移发布新版本。当前未找到可用的既有聊天测试入口，已知运行的向量编码器不能完成该实测。旧多轮提取实验不算本候选的验证。

## 获取正式版本

```http
GET /v1/prompts/memory.extract/1
```

读取接口已实现，按指定版本定向查询 Prompt。返回 `source_key`、`version`、`system_prompt`、`user_prompt`、`output_schema`、`max_output_tokens`、`enable_thinking`、`reasoning_budget`；`output_schema` 是 JSON 对象。缺少该版本时返回 HTTP 404、`prompt_not_published`；版本小于 1 返回 HTTP 400、`prompt_version_invalid`。当前尚无已发布的 `memory.extract` 记录，因此不能把接口存在理解为 v1 已可用。

调用方固定使用经过验证的版本，不自动切换到最新版本。服务只交付数据库记录，不运行聊天模型，不接受 HTTP 请求修改 Prompt，不公开旧流程的 Prompt。

## 调用方接入顺序

1. 获取指定版本的 Prompt，构造下列输入对象并 JSON 序列化。原文保持原样，人物上下文来自调用方已经确定的信息。
2. 将序列化结果一次替换到 `user_prompt` 的 `{{input_json}}`；不递归替换输入里的同名文本，不另加字段要求或业务指令。发送 `system_prompt` 和替换后的 `user_prompt`，执行一次聊天模型调用。
3. 只有调用方 Provider 已明确支持相应结构化输出适配时才传 `output_schema`，适配不得删除约束或改变字段；不支持时，不宣称已启用约束输出。两种情况下均校验结果。
4. 确认响应完整且满足该 Schema，核对引文和局部引用。被截断、拒绝或校验失败的响应不提交，也不靠第二次模型复核或自动修复掩盖失败。
5. `relations` 为空表示这次没有输出可写入的关系，调用方跳过记忆写入；不把空数组提交给要求至少一条关系的 API。非空时，调用方附加 `operation_key`、`source` 后提交[写入 API](../api/structured-memory.md)。

输入对象示例（接入示例，非模型实测结果）：

```json
{
  "source_text": "我喜欢吃苹果。",
  "source_author": "用户",
  "owner_label": "记忆拥有者",
  "source_author_is_owner": false
}
```

`source_author_is_owner` 只能来自确定的身份关系，未知填 null，不能按称呼判断。输入上下文必须和最终请求的库、`source.author` 及说话人身份一致。

## 和写入 API 的对应

模型输出只有 `relations`；关系必填项、角色、文字值、否定和 modality 与现有 API 一致。候选要求新提及始终带局部 `ref`；API 也允许省略 ref，但同名不同对象应明确区分。本候选不让模型产生 `entity_id`、外部 identity 或 `byte_start`：已有身份由调用方基于确定映射绑定，重复引文的 UTF-8 位置由调用方程序确定，无法确定时报告歧义。

JSON Schema 描述输出形状；后端继续校验关系非空、predicate 不超过 240 个 UTF-8 字节、引文真实存在且可定位、相同 ref 的 kind/label 一致及身份属于本库。JSON Schema 的字符长度不能替代 UTF-8 字节检查；字段约束通过不等于自然语言理解正确。候选中的 predicate 要求保持简短，正式实测还须核对字节限制。

本次沿用现有关系入口，没有修改记忆定义或数据库载荷。当前入口不支持关系指向另一条关系，且单个 modality 不能表达任意嵌套转述、计划和条件；候选不能据此宣称能完整提取任意复杂原文。

## 发布前待完成

用真实适用数据核对说话人与拥有者分离、引语指代、否定、计划／梦境、逐字证据，以及多句中同一对象的连续引用。已有讨论中的“赠书 → 借出 → 归还”应保留三条关系和同一本书，不给后两次动作继承原文没有说明的地点。实测还须覆盖空结果、重复引文及响应长度；记录实际模型、调用次数、原始响应和逐项语义核对结论。

通过并获得确认后，新增 Prompt 迁移，同步核对 Provider 输出约束与服务校验，按指定版本发布。已有 Prompt 记录不可覆盖；已有真实数据库的迁移执行遵守数据操作授权，不由读取接口或普通启动自动进行。

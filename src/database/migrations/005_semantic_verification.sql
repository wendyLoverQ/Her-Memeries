-- 写入前核对原文与候选语义；开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
INSERT INTO Prompt VALUES('memory.verify',1,'核对候选关系框架是否被原文直接支持。你不生成新内容，不修正候选，只给每个 frame_id 一个判断。
actor 是行为者或感受主体，object 是作用/评价对象，sender 是给出者，recipient 是接收者。重点检查施受方向：“小王陪我”不能变成“我陪小王”。@source_author 只指原文的我。候选可以只保留原文的一部分，不必包含全部内容；但已经输出的角色和数值必须有依据。
区分实际陈述、计划、梦境和假设；梦到某人不证明现实见到他或他在现实叫醒我。别人的年龄不属于我。否定不能遗漏或反转。时间保留原词或等义书写，不按今天补日期。不要从行为推断动机或永久性格。
支持明确时 status=supported,reason=supported；明确错误时 rejected；无法确定时 uncertain。理由只使用给定枚举。每个候选恰好判断一次，不能因为格式正确就接受。输出JSON。','原文：
{{evidence}}
候选（按 frame_id 逐个检查）：
{{frames}}','{"type": "object", "additionalProperties": false, "required": ["checks"], "properties": {"checks": {"type": "array", "items": {"type": "object", "additionalProperties": false, "required": ["frame_id", "status", "reason"], "properties": {"frame_id": {"type": "string"}, "status": {"type": "string", "enum": ["supported", "rejected", "uncertain"]}, "reason": {"type": "string", "enum": ["supported", "actor_reversed", "role_mismatch", "modality_mismatch", "unsupported", "time_mismatch", "negation_mismatch", "ambiguous"]}}}}}}',1024,0);
PRAGMA user_version=5;

-- 可追溯人格整理与已验证的向量契约；开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
ALTER TABLE personality_revision ADD COLUMN processed_seq INTEGER NOT NULL DEFAULT 0 CHECK(processed_seq>=0);
ALTER TABLE personality_revision ADD COLUMN processed_component_id TEXT NOT NULL DEFAULT '';
ALTER TABLE personality_revision ADD COLUMN scope_complete INTEGER NOT NULL DEFAULT 0 CHECK(scope_complete IN (0,1));
ALTER TABLE personality_revision ADD COLUMN is_sealed INTEGER NOT NULL DEFAULT 0 CHECK(is_sealed IN (0,1));
ALTER TABLE personality_item ADD COLUMN event_quote TEXT;
ALTER TABLE personality_item ADD COLUMN meaning_quote TEXT;
DROP TRIGGER personality_revision_no_update;
CREATE TRIGGER personality_seal BEFORE UPDATE ON personality_revision BEGIN
 SELECT CASE WHEN OLD.is_sealed<>0 OR NEW.is_sealed<>1 OR
  NEW.owner_id<>OLD.owner_id OR NEW.revision<>OLD.revision OR
  NEW.source_snapshot_seq<>OLD.source_snapshot_seq OR NEW.model_id<>OLD.model_id OR NEW.model_hash<>OLD.model_hash OR
  NEW.prompt_key<>OLD.prompt_key OR NEW.prompt_version<>OLD.prompt_version OR NEW.generated_at<>OLD.generated_at OR
  NEW.input_digest<>OLD.input_digest OR NEW.processed_seq<>OLD.processed_seq OR
  NEW.processed_component_id<>OLD.processed_component_id OR NEW.scope_complete<>OLD.scope_complete
 THEN RAISE(ABORT,'personality_version_immutable') END;
 SELECT CASE WHEN EXISTS(SELECT 1 FROM personality_item i WHERE i.owner_id=NEW.owner_id AND i.revision=NEW.revision AND
  (NOT EXISTS(SELECT 1 FROM personality_evidence e WHERE e.owner_id=i.owner_id AND e.revision=i.revision AND e.item_id=i.item_id)
   OR (i.kind='core_memory' AND (i.status<>'supported' OR i.event_quote IS NULL OR i.meaning_quote IS NULL))))
 THEN RAISE(ABORT,'personality_evidence_required') END;
END;
CREATE TRIGGER personality_item_sealed BEFORE INSERT ON personality_item
 WHEN (SELECT is_sealed FROM personality_revision WHERE owner_id=NEW.owner_id AND revision=NEW.revision)<>0
 BEGIN SELECT RAISE(ABORT,'personality_version_sealed'); END;
CREATE TRIGGER personality_evidence_sealed BEFORE INSERT ON personality_evidence
 WHEN (SELECT is_sealed FROM personality_revision WHERE owner_id=NEW.owner_id AND revision=NEW.revision)<>0
 BEGIN SELECT RAISE(ABORT,'personality_version_sealed'); END;

INSERT INTO embedding_space VALUES('4c119ba35c28349754e44ebc12bd9d01','elya_local',
 'google/embeddinggemma-300m-q8_0-0f741b5','b5ce9d77a3fc4b3b39ccb5643c36777911cc4eb46a66962eadfa3f5f60490d63',
 'b5ce9d77a3fc4b3b39ccb5643c36777911cc4eb46a66962eadfa3f5f60490d63','text',768,'float32_le','mean','L2','cosine');
INSERT INTO embedding_profile VALUES('8ca1925469a73af58083449a36194701','4c119ba35c28349754e44ebc12bd9d01',
 'embeddinggemma/b5ce9d77a3fc4b3b39ccb5643c36777911cc4eb46a66962eadfa3f5f60490d63',1,
 'component-projection-v1: predicate, negation, modality and declared targets; labels use frozen descriptor versions from the same memory.',
 'title: none | text: ','task: search result | query: ',1,0,512,'llama.cpp','b10569');
INSERT INTO Prompt VALUES('memory.identify',1,'从一篇原文中识别值得保留的完整记忆表达。此步只理解原文，不拆成字段、数据库或角色列表。
每条只输出 statement 与 evidence_ids。statement 用一句独立、完整、具体的中文表达一项事实、经历、计划、感受或观点，保留明确的主体、否定、时间条件和信息归属。证据编号引用输入行，不抄写引文。输出紧凑JSON。
原文作者的一人称统一写为 @source_author。被转述的人仍用原文称呼；不能把作者换成阅读者或记忆库拥有者。
合并表达外壳和修辞，不把“承认、表示、回头望望、说过”等单独当作记忆。例如“我承认自己低精力，只做省力的事”，可记为“@source_author 自称低精力，并倾向于省力的做事方式。”
必须保留一项表达的关键内容：评价谁、评价为什么；谁给谁什么；何时计划做什么。不要只写“作者认为德约”或只有“计划周五下午”。同一计划的日期与计划内容必须在同一条中。
“她说已经参加彩排，周五会受表彰”应保留“她转述自己已经参加彩排”与“她计划周五接受表彰”两项的时态区别。未来计划不能改为已完成。
“梦到某人，被吓醒，醒来觉得好笑”不能改为现实见过那个人，也不能把醒来后的感受写成仍在梦中。不猜是谁在现实把作者叫醒。
反问如果无法可靠理解则标未解析，不按字面制造相反事实。普通修辞感慨没有具体内容时不生成事件。不要编造精确日期、年龄、身份、数值或性格标签；时间原词不能用当前年份补全。
重要信息不可遗漏或只留下无意义碎片；一段短文通常只需要少量完整表达。无法可靠保留的原文编号放入 unresolved_ids。只输出指定JSON。
人物称呼必须使用原文原词，不能补全昵称、简称或你知道的真实姓名。不要把原文问题的预设当作事实。
例如“我喜欢苹果”只产生“@source_author 喜欢苹果”一项；“小赵说明天去图书馆”应保留计划性质，不能变成已经去过。
','原文第一人称由后端绑定为 @source_author。以下是同一篇原文中可作为明确陈述处理的片段：
{{source_lines}}','{"type": "object", "additionalProperties": false, "required": ["memories", "unresolved_ids"], "properties": {"memories": {"type": "array", "items": {"type": "object", "additionalProperties": false, "required": ["statement", "evidence_ids"], "properties": {"statement": {"type": "string", "minLength": 1}, "evidence_ids": {"type": "array", "minItems": 1, "items": {"type": "string"}}}}}, "unresolved_ids": {"type": "array", "items": {"type": "string"}}}}',2048);
INSERT INTO Prompt VALUES('memory.structure',1,'把一项完整记忆表达整理成少量关系框架。只整理主体、谓词、必要角色和修饰，不生成数据库表、全局ID、版本、分数或向量。输出紧凑JSON。
以原文证据为准。规范表达也可能有改写错误；人物称呼只能使用原文原词，不补全昵称、名字，不猜身份。原作者的一人称固定为 @source_author。人物确实不明用 kind=unknown,value=@unknown。
每个框架必须有 actor；actor 是该关系的主体/行为者/状态持有者，不能将转述者当作事件参加者。物品用 object；给予/寄送要保留发出者、物品和接收者。收到物品时可用 actor=接收者、sender=给出者。recipient 不是被购买的物品。
必要时分开一项表达中的不同状态：过去参加与将来受表彰是两个框架，分别保留其时态和时间；梦到与醒来后的感受也要分开，不能把醒后感受放进梦中。不要另建没有对象或内容的“表示/说过/计划”框架。
评价必须保留 actor=评价者、object=被评价者、value=具体评价。例如“我认为小赵勇敢”必须有 value=勇敢，不能只留下“我认为小赵”。
roles 的 value/time 是文本原词，kind=text；其他角色是实体，kind 从 person/object/place/concept/unknown 选择。时间写原词，不计算年份或生日。若涉及年龄，只在原文明确报告年龄时用 predicate=年龄 和 value=原文年龄；感叹某年龄的人生不等于已经确认当前年龄。
predicate 为简短中文词。否定用 negated 表达，保留肯定形式的谓词。modality 是内容的陈述/计划/想象性质；未来内容优先用 planned，梦中内容用 imagined，醒后真实感受用 asserted。转述者可额外放在 reporter 角色，不能因此丢掉未来计划性质。
只保留有原文依据的内容，不补未给出的颜色、地点、数量或动机。不能可靠整理时 frames 为空。','待核对的记忆表达：
{{statement}}

原文证据：
{{evidence}}','{"type": "object", "additionalProperties": false, "required": ["frames"], "properties": {"frames": {"type": "array", "items": {"type": "object", "additionalProperties": false, "required": ["predicate", "roles", "negated", "modality"], "properties": {"predicate": {"type": "string", "minLength": 1}, "roles": {"type": "array", "minItems": 1, "items": {"oneOf": [{"type": "object", "additionalProperties": false, "required": ["role", "kind", "value"], "properties": {"role": {"type": "string", "enum": ["actor", "object", "recipient", "sender", "reporter", "place"]}, "kind": {"type": "string", "enum": ["person", "object", "place", "concept", "unknown"]}, "value": {"type": "string", "minLength": 1}}}, {"type": "object", "additionalProperties": false, "required": ["role", "kind", "value"], "properties": {"role": {"type": "string", "enum": ["value", "time"]}, "kind": {"type": "string", "enum": ["text"]}, "value": {"type": "string", "minLength": 1}}}]}}, "negated": {"type": "boolean"}, "modality": {"type": "string", "enum": ["asserted", "reported", "planned", "imagined", "conditional", "undetermined"]}}}}}}',1536);
INSERT INTO Prompt VALUES('memory.reflect',1,'从主体记忆中选择有明确依据的自我认识与核心经历。引用 quotes 中的编号，禁止复制或改写引文。
self_statements：至多4个编号，选择主体本人明确表达的喜好、价值、自我认识。每个编号代表一条自述，优先清楚完整，避免第三人的特点。
hypotheses：最多2条谨慎的非诊断性倾向，每条包括 statement（以“这些记录提示”开头）和 quote_ids（来自两份独立原文）。资料不足则空。不推断未明说的身份、疾病、动机或永久人格。
core_memories：最多3项，event_quote_id 指过去的一项具体经历，meaning_quote_id 指同一主体明确说这项经历在多年后或今天仍被回想/改变了自我认识的原句。两者必须指向同一经历的前后联系，不能拼接无关故事。只有两种依据同时存在才选，否则空。普通喜好、当前低精力、近期练习总结、最近的感悟或坚持不等于核心经历。童年单独出现也不够；需要“后来/如今/今天仍然”与那项过去经历的明确联系。不能仅据运动员的精神推断主体人格。
已有摘要是上轮整理，只供检查连续性，不是新增证据。模型不能证明人格因果；本轮只返回选择与谨慎线索。输入无日期则未知。仅输出JSON。
一个正例：过去“小时候父亲教我修自行车”，现在“如今修东西还会想起父亲教我的耐心”，这两句可以分别作为 event 与 meaning。只说小时候修过车则不能。请逐一检查每份记忆有无这种显式联系，再返回少量选择。','主体记忆（quotes 为不可改写原文）：
{{memories}}
上一版选择：
{{previous}}
后端生涯信息：
{{biography}}','{"type": "object", "additionalProperties": false, "required": ["self_statements", "hypotheses", "core_memories"], "properties": {"self_statements": {"type": "array", "maxItems": 4, "items": {"type": "string", "minLength": 1}}, "hypotheses": {"type": "array", "maxItems": 2, "items": {"type": "object", "additionalProperties": false, "required": ["statement", "quote_ids"], "properties": {"statement": {"type": "string", "minLength": 1}, "quote_ids": {"type": "array", "minItems": 2, "maxItems": 2, "items": {"type": "string", "minLength": 1}}}}}, "core_memories": {"type": "array", "maxItems": 3, "items": {"type": "object", "additionalProperties": false, "required": ["event_quote_id", "meaning_quote_id"], "properties": {"event_quote_id": {"type": "string", "minLength": 1}, "meaning_quote_id": {"type": "string", "minLength": 1}}}}}}',2048);
PRAGMA user_version=3;

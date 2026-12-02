-- 每个模型步骤记录独立思考预算；开发 App：Codex；模型：GPT-6；模型 ID 无法确认。
ALTER TABLE Prompt ADD COLUMN ReasoningBudget INTEGER CHECK(ReasoningBudget IS NULL OR ReasoningBudget>=0);
CREATE TRIGGER prompt_reasoning_budget BEFORE INSERT ON Prompt
 WHEN (NEW.EnableThinking=1 AND (NEW.ReasoningBudget IS NULL OR NEW.ReasoningBudget>=NEW.MaxOutputTokens))
 OR (NEW.EnableThinking=0 AND NEW.ReasoningBudget IS NOT NULL AND NEW.ReasoningBudget<>0)
 BEGIN SELECT RAISE(ABORT,'prompt_reasoning_budget_invalid'); END;
INSERT INTO Prompt SELECT SourceKey,4,SystemPrompt,UserPrompt,OutputSchemaJson,MaxOutputTokens,EnableThinking,2048
 FROM Prompt WHERE SourceKey='memory.structure' AND Version=3;
INSERT INTO Prompt SELECT SourceKey,3,SystemPrompt,UserPrompt,OutputSchemaJson,MaxOutputTokens,EnableThinking,768
 FROM Prompt WHERE SourceKey='memory.verify' AND Version=2;
PRAGMA user_version=7;

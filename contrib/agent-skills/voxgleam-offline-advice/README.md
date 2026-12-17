# 任选 Agent，手动生成离线建议

1. 在 VoxGleam 的「试音特征」量测，再点「复制特征」。第二轮可额外复制**已应用**的草稿数值（客户端有「复制草稿」时）。
2. 只有你愿意把这些数值交给所选工具时，才把 [提示词](PROMPT.md) 与选中的 JSON 手动贴进一个干净的会话。不贴录音、文件名、路径、工程、账号、密钥。声择不发送这些内容；Agent 客户端可能使用在线模型、加载它自己的上下文或保留历史。不要把“在本机启动客户端”当成数据不出机。
3. 有建议时，只把 Agent 返回的 v1 JSON 贴回「离线建议」，点「校验」，看清参数差异后决定是否「应用」。`NO_SUGGESTION` 直接忽略，不粘贴。听感差异用原有等响对比确认；这里不承诺能修复咬字、哑音或 AI 感。

**无需安装。** 这个目录不在任一客户端的自动加载位置，也没有脚本、工具、MCP 或 hooks 作为 Skill 的运行依赖。以下只供希望自己配置一次的人手动选择，生成器仅打印文本，不改配置。不要把模板输出加入全局配置、自动工具或权限白名单。

- **Codex**：`python3 render_skill.py codex` 打印 `SKILL.md`，`python3 render_skill.py codex-policy` 打印 `agents/openai.yaml`。两份文件要一起保存到你选定的独立工作目录里的 `.agents/skills/voxgleam-offline-advice/`，保留关闭隐式调用的策略，然后在该目录明确使用 `$voxgleam-offline-advice`。参见 [Codex 加载位置](https://learn.chatgpt.com/docs/build-skills#where-codex-loads-local-skills) 和 [调用策略](https://learn.chatgpt.com/docs/build-skills#optional-metadata)。
- **Claude Code**：`python3 render_skill.py claude` 打印带 `disable-model-invocation: true` 的 `SKILL.md`。如果你明确要安装，把它放到选定的独立工作目录里的 `.claude/skills/voxgleam-offline-advice/`，再使用 `/voxgleam-offline-advice`。参见 [Claude Code Skill 文档](https://code.claude.com/docs/en/skills#control-who-invokes-a-skill)。
- 若工具不支持对应的手动策略，或状态未明确，直接走第 2 步复制提示词，不安装。不要用自动执行代替“校验”和“应用”。

## 离线自测

从仓库根目录可选编译现有只读 CLI，再运行模板与样例核验。Windows 请用 `py -3` 或可用的 Python 3，传入你实际构建的 `voxgleam-suggestion-review.exe`（多配置生成器通常在 `build/Release/`）。

    cmake -S . -B build -DVOXGLEAM_BUILD_LOCAL_REVIEW_TOOLS=ON
    cmake --build build --config Release --target voxgleam-suggestion-review
    python3 contrib/agent-skills/voxgleam-offline-advice/verify_golden.py build/voxgleam-suggestion-review

此测试只把固定合成样例交给你指定的本地 CLI，不启动 Codex、Claude、监听器或模型。它验证两种模板、原样 v1 输出、首轮与后续样例及拒绝边界；CLI 基线是 neutral-v1，不是当前工程，也不能证明在线模型遵守提示词或建议的听感质量。实际客户端加载和生成仍需独立验证、另行授权。

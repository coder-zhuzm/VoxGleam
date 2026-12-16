# 发布产品介绍页

`site/index.html` 是单文件静态站：样式、图标和合成 WAV 的 Linux 界面截图均内嵌；不依赖 CDN、构建工具、后端或上传接口。直接在浏览器打开即可预览。

## 由仓库管理员启用 GitHub Pages

1. 在仓库打开 **Settings → Pages**，将 **Source** 设为 **Deploy from a branch**。
2. 选 **`pages-source` → `/ (root)` → Save**。该分支当前只包含产品页和 `.nojekyll`，不发布主分支源码或开发文档。
3. 等部署成功后，用 Pages 设置页显示的 URL 检查首页。之后更新首页时，同步更新 `pages-source` 根目录的 `index.html`。

仓库目前是私有的。GitHub Free 不支持直接从私有仓库托管 Pages。若当前套餐不支持，可单独建一个公开的纯静态站仓库，只放 HTML 和 `.nojekyll`，不必把本项目源码仓改为公开。即使源仓仍是私有，启用 Pages 后网站也可能是公开的；GitHub 链接仍遵守源码仓的访问权限。

[GitHub 官方文档：配置发布源](https://docs.github.com/en/pages/getting-started-with-github-pages/configuring-a-publishing-source-for-your-github-pages-site)

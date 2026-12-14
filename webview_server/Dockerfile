# Playwright 官方镜像自带 Chromium，无需运行时下载浏览器
FROM mcr.microsoft.com/playwright:v1.49.1-jammy

WORKDIR /app
COPY package.json ./
RUN npm config set registry https://registry.npmmirror.com \
    && npm install --omit=dev --no-audit --no-fund \
    && npm cache clean --force
COPY server.mjs run.sh ./
RUN chmod +x /app/run.sh

CMD [ "/app/run.sh" ]
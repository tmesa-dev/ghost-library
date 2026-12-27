# Ghost server image. Build from the repo root:  docker build -f deploy/Dockerfile -t ghost-server .
FROM mcr.microsoft.com/dotnet/sdk:10.0 AS build
WORKDIR /src
COPY src/Ghost.Core src/Ghost.Core
COPY src/Ghost.Backend src/Ghost.Backend
RUN dotnet publish src/Ghost.Backend -c Release -o /out

FROM mcr.microsoft.com/dotnet/aspnet:10.0
WORKDIR /app
COPY --from=build /out .
ENV ASPNETCORE_URLS=http://+:5080 Ghost__DataDir=/data
VOLUME /data
EXPOSE 5080
ENTRYPOINT ["dotnet", "Ghost.Backend.dll"]

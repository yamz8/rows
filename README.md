# Rows

Query the databases Omarchy runs in Docker.

![Rows showing a query and its rows](screenshot.png)

Rows is a query window for the six development databases from Install > Development > Docker DB: MySQL, PostgreSQL, Redis, MongoDB, MariaDB, and MSSQL. It talks to them on localhost through each engine's own client, and lists the tables, keys, or collections once a connection is ready. Pick one to query it. It never opens the Docker socket, so starting and stopping a database stays with Docker DB and lazydocker.

A missing client is reported in the window, with the package that provides it:

| Engine | Client | Install |
| --- | --- | --- |
| PostgreSQL | `psql` | `omarchy pkg add postgresql-libs` |
| MySQL, MariaDB | `mysql`, `mariadb` | `omarchy pkg add mariadb-clients` |
| Redis | `redis-cli` | `omarchy pkg add valkey` |
| MongoDB | `mongosh` | `omarchy pkg aur add mongosh-bin` |
| MSSQL | `sqlcmd` | `omarchy pkg aur add mssql-tools` |

MySQL and MariaDB share port 3306. Rows reads the server's greeting so the one that is not running says so, instead of both looking ready.

## Shortcuts

| Key | Action |
| --- | --- |
| Ctrl+Enter | Run the query |
| Ctrl+. | Cancel the query |
| Ctrl+R | Refresh status |
| Ctrl+Up / Ctrl+Down | Previous or next database |
| F1, Ctrl+? | Show or hide the shortcuts |
| Ctrl+Q | Quit |
| Ctrl+W | Close |

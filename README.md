# Rows

Query the databases Omarchy runs in Docker.

![Rows showing a query and its rows](screenshot.png)

Rows is a query window for the six development databases from Install > Development > Docker DB: MySQL, PostgreSQL, Redis, MongoDB, MariaDB, and MSSQL. It talks to them on localhost through each engine's own client, with the logins that installer sets up, so there is nothing to configure: a database that is running is ready to query.

- **Query.** Type a statement and press Ctrl+Enter. Rows come back as a table, and a click on a row shows it field by field.
- **Browse.** Pick a table, key, or collection from the side. A SQL table opens a page at a time, with its column types, indexes, and foreign keys. Click a column to sort by it, Shift+click to sort by several, and Ctrl+F to filter the rows.
- **Explain.** Ctrl+E shows the plan for the query in the box without running it.
- **Keep.** Ctrl+Shift+C copies the picked row, and Ctrl+S or Ctrl+Shift+S saves the result as CSV or JSON.

It follows the Omarchy theme and language as they change. It never opens the Docker socket, so starting and stopping a database stays with Docker DB and lazydocker.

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
| Ctrl+E | Explain the query |
| Ctrl+. | Cancel the query |
| Ctrl+R | Refresh status |
| Ctrl+Up / Ctrl+Down | Previous or next database |
| Ctrl+Shift+Up / Ctrl+Shift+Down | Previous or next table |
| Ctrl+F | Filter the rows |
| Ctrl+Shift+C | Copy row |
| Ctrl+S | Save the result as CSV |
| Ctrl+Shift+S | Save the result as JSON |
| F1, Ctrl+? | Show or hide the shortcuts |
| Ctrl+Q | Quit |
| Ctrl+W | Close |

## Build

Rows needs CMake, a C++17 compiler, and Qt 6 (base, declarative, and SVG), all part of Omarchy.

```sh
bin/build                               # builds build/rows
bin/test                                # builds, then runs the tests offscreen
cmake --install build --prefix ~/.local # puts Rows in the app launcher
```

## License

MIT. See [LICENSE](LICENSE).

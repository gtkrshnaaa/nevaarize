# Supremacy WMS

Standalone Warehouse Management System built with Supremacy (`engine/` DSL: `routeDsl`, `model`, `response`, `query`, `bone`, `validator`, `store`).

## Features

- Overview dashboard with live KPI cards (`Total SKUs`, `Total Units`, `Low Stock Alerts`, `Warehouses`, `Movements`), low-stock alert list, and recent stock movements.
- Full Inventory SKU CRUD (`Create`, `Search`, `Edit`, `Delete`) with automatic stock status badges (`In Stock`, `Low Stock`, `Out of Stock`).
- Warehouse & Zone registry (`Create`, `Delete`).
- Stock Movements (`IN` / `OUT`) with automatic quantity updates and negative-stock rejection (`HTTP 400`).
- JSON API endpoints (`/api/summary`, `/api/items`, `/api/movements`).

## Run

```bash
bash products/framework/supremacy/projects/wms/run.sh 20000
```

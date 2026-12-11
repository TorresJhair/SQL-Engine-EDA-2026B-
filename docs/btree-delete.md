# Borrado en el Árbol B+ (`BTree::erase`)

`BTree::erase(key, rowid)` es un **borrado perezoso**: busca el par `(key, rowid)`, lo saca de
su hoja y reescribe solo esa página. No redistribuye con hermanos, no fusiona nodos, no toca
los internos y no cambia la raíz ni la altura.

Así lo hacen los motores reales. PostgreSQL no fusiona páginas del B-tree al borrar (solo
recicla las que quedan vacías, durante `VACUUM`), y SQL Server deja *ghost records* que limpia
un proceso aparte. Las hojas que quedan poco llenas se recuperan reconstruyendo el índice
(`REINDEX` / `ALTER INDEX ... REBUILD`), no en cada borrado.

## Cómo encuentra el par

1. Baja como `search`: `findLeaf(key, Bias::Left)` lleva a la hoja más a la izquierda que
   puede tener la clave.
2. Recorre `nextLeaf` mientras la clave siga apareciendo, porque las copias de una clave
   pueden cruzar varias hojas ([`btree-insert.md`](btree-insert.md) §4).
3. Compara también el `RowID`: el árbol admite duplicados, así que se borra **ese** par y no
   cualquier entrada con la misma clave.
4. Si encuentra una clave mayor antes de dar con el par, devuelve `Status::NotFound` sin
   escribir nada.

La hoja se edita sobre una copia de `data()` y se reconstruye con `BTreeNode::fromData`, así
que el formato congelado del nodo ([`btree-node.md`](btree-node.md)) no cambia.

## Qué invariante se relaja y por qué `search` sigue siendo exacto

| Invariante | ¿Se mantiene? |
|---|---|
| Claves ordenadas dentro de cada nodo | Sí: sacar un elemento no desordena |
| Separadores `izq <= s <= der` | Sí: las claves de cada hijo son un subconjunto de las que había |
| Todas las hojas a la misma profundidad | Sí: no cambia la forma del árbol |
| Cadena `nextLeaf` en orden | Sí: no se mueve ninguna hoja |
| Ocupación mínima `t-1` en nodos que no son raíz | **No**: una hoja puede quedar con menos claves, o vacía |

`search` baja con los separadores, que siguen acotando bien, y en la hoja recorre `nextLeaf`.
Una hoja vacía simplemente se salta: `searchInNode` da `idx == keyCount` y se pasa a la
siguiente. Por eso el resultado es exacto. Lo único que se pierde es densidad: con muchos
borrados el árbol tiene más páginas de las necesarias.

`tests/TreeInvariants.h` tiene `checkInvariants(tree, allow_underflow = true)` para los árboles
con borrados. Verifica todo lo anterior salvo la ocupación mínima, y no usa una hoja vacía para
acotar un separador.

## Límites

- La altura nunca baja, aunque se borren todas las claves (el árbol vacío sigue siendo válido
  y acepta inserciones).
- Las páginas de las hojas vacías no se liberan. Un `REINDEX` podría reconstruir el índice
  con `bulkLoad` a partir del heap.

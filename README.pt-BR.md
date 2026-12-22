# Price Check

[English](README.md) | **Português**

Plugin de preços para Path of Exile 2: aperte **Alt+E** com o cursor sobre um item e veja quanto ele vale numa janela sobre o jogo, sem outro programa aberto.

- **Equipamentos, joias e mapas**: busca no site de trade pelos mods do item e mostra os 10 anúncios mais baratos, com uma estimativa (a mediana deles).
- **Moedas, gemas e únicos**: mostra o preço do poe2scout. Para únicos, também busca no site de trade.
- **O cartão do item é a busca**: clique numa linha para incluí-la ou tirá-la da busca e arraste o mínimo e o máximo ao lado. Tiers, prefixos, sufixos e rolagens aparecem à esquerda.
- **Quatro buscas prontas**: base para craft, rápida, exata e ampla.
- Filtre os anúncios por moeda, tipo de venda e data, ou abra a mesma busca no site.
- Esc ou um clique fora fecha a janela.

O jogo precisa estar em inglês. A janela aparece em inglês ou português.

## Como funciona

O atalho só existe enquanto o jogo está em primeiro plano. O plugin manda o comando de copiar do próprio jogo (Ctrl+Alt+C), lê o texto do item e devolve o que estava na sua área de transferência.

A busca usa a API do site oficial, sem login. O site limita as buscas por endereço de internet: 5 em 10 s, 15 em 1 min, 30 em 5 min e 600 em 6 h. Quem passa disso fica bloqueado por um tempo (30 min no limite de 5 min), então o plugin para antes e avisa quanto falta. Outros programas de preço na mesma rede gastam o mesmo limite.

## Compilar

Com o Visual Studio 2022 (ou Build Tools) e as ferramentas de C++:

```
msbuild PriceCheck.sln -p:Configuration=Release -p:Platform=x64
```

O resultado fica em `x64\Release\Plugins\PriceCheck`. O GitHub Actions faz o mesmo a cada push. Uma tag `vX.Y.Z`, igual à versão em `PriceCheck.cpp`, publica a release com as notas de `RELEASE_NOTES.md`.

| Comando | Para quê |
|---|---|
| `tests\run.cmd` | Testes, sem internet. Com `--live`, também faz seis buscas no site. |
| `tests\preview.cmd` | Compila um programa que desenha a janela em imagens, sem o jogo. |
| `python tools/build_data.py` | Atualiza `data/` com os dados do Exiled Exchange 2 (depois de um patch com mods ou itens novos). |
| `python tools/plugin_i18n/gen.py Plugins/PriceCheck` | Refaz o cabeçalho de textos depois de mudar `lang/en.json`. |

Este projeto não é afiliado à Grinding Gear Games.

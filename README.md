# Price Check

Plugin para Path of Exile 2: aperte **Alt+E** com o cursor sobre um item e veja o preço dele numa janela sobre o jogo, sem outro programa aberto.

- **Equipamentos, joias e mapas**: busca no site de trade pelos mods do item, com os 10 anúncios mais baratos e uma estimativa (a mediana deles).
- **Moedas, gemas e únicos**: mostra o preço do poe2scout que o próprio POE já carrega.
- Dá para desmarcar mods, arrastar os mínimos, exigir só parte dos mods, trocar o tipo de anúncio e abrir a mesma busca no site.
- Esc ou um clique fora fecha a janela.

O jogo precisa estar em inglês. A janela aparece em português ou inglês, conforme o idioma do POE.


## Como funciona

O atalho só existe enquanto o jogo está em primeiro plano. O plugin manda o comando de copiar do próprio jogo (Ctrl+Alt+C), lê o texto do item e devolve o que estava na sua área de transferência.

A busca usa a API do site oficial, sem login. O site limita as buscas por endereço de internet: 5 em 10 s, 15 em 1 min, 30 em 5 min e 600 em 6 h. Quem passa disso fica bloqueado por um tempo (30 min no limite de 5 min), então o plugin para antes e avisa quanto falta. Outros programas de preço na mesma rede gastam o mesmo limite.

## Compilar

Com o Visual Studio 2022 (ou Build Tools) e as ferramentas de C++:

```
msbuild PriceCheck.sln -p:Configuration=Release -p:Platform=x64
```

O resultado fica em `x64\Release\Plugins\PriceCheck`. O GitHub Actions faz o mesmo a cada push; uma tag `vX.Y.Z`, igual à versão em `PriceCheck.cpp`, publica a release com as notas de `RELEASE_NOTES.md`.

| Comando | Para quê |
|---|---|
| `tests\run.cmd` | Testes, sem internet. Com `--live`, também faz seis buscas no site. |
| `tests\preview.cmd` | Compila um programa que desenha a janela em imagens, sem o jogo nem o POE. |
| `python tools/build_data.py` | Atualiza `data/` com os dados do Exiled Exchange 2 (depois de um patch com mods ou itens novos). |
| `python tools/plugin_i18n/gen.py Plugins/PriceCheck` | Refaz o cabeçalho de textos depois de mudar `lang/en.json`. |


Este projeto não é afiliado à Grinding Gear Games.

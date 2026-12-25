# Price Check

[English](README.md) | **Português**

Plugin de preços para Path of Exile 2: aperte **Alt+E** com o cursor sobre um item e veja quanto ele vale numa janela sobre o jogo, sem outro programa aberto.

- **Equipamentos, joias e mapas**: busca no site de trade pelo que o item dá e mostra os anúncios mais baratos, com uma estimativa (a mediana dos 10 primeiros). Pare o cursor sobre um anúncio para ver o item.
- **Totais**: resistência elemental, vida, mana, escudo de energia e atributos são buscados somados, como os compradores fazem.
- **Moedas, gemas e únicos**: mostra os preços do poe2scout e do poe.ninja e os últimos 7 dias. Para moedas, mostra também o que os vendedores oferecem agora; para únicos, os anúncios.
- **Únicos não identificados**: reconhecidos pela arte quando o item está no inventário ou no baú aberto. Nos outros casos, a janela mostra quais únicos a base pode ser, com imagens e preços.
- **O cartão do item é a busca**: clique numa linha para incluí-la ou tirá-la da busca e clique no mínimo ou no máximo ao lado para digitar um número, ou arraste. Tiers, prefixos, sufixos e rolagens aparecem à esquerda. Os mods ocultos (runas, o que um total já soma, nível exigido) ficam a um clique, ou sempre visíveis se você ligar isso nas configurações.
- **Templates**: ampla (-10%), base para craft, preço rápido e busca exata. As configurações definem com qual delas os itens únicos, raros, mágicos e normais abrem, e a margem.
- **Ir ao vendedor**: um clique no anúncio o abre no site de trade ou leva seu personagem ao esconderijo do vendedor (desligado por padrão, veja abaixo).
- A janela abre no meio da tela, ao lado do cursor ou nas coordenadas que você escolher. Dá para travá-la ali, para que o mouse não a arraste.
- Também entram na busca, com um clique: prefixos e sufixos vazios, o que a waystone dá, fraturado, santificado, espelhado e corrompido duas vezes.
- Imagens do item e das moedas, do servidor de imagens do próprio jogo.
- Filtre os anúncios por moeda, tipo de venda e data, ou abra a mesma busca no site.
- Esc ou um clique fora fecha a janela.

O jogo precisa estar em inglês. A janela aparece em inglês ou português.

## Como funciona

O atalho só existe enquanto o jogo está em primeiro plano. O plugin manda o comando de copiar do próprio jogo (Ctrl+Alt+C), lê o texto do item e devolve o que estava na sua área de transferência. Enquanto você digita um número na janela, as teclas numéricas vão para ela e não para o jogo. Quando você solta o atalho, ele avisa de novo ao jogo que o Alt foi solto, porque o jogo mantém o tooltip do item na tela enquanto acha que o Alt está pressionado.

A busca usa a API do site oficial, sem login (fora a viagem, abaixo). O site limita as buscas por endereço de internet: 5 em 10 s, 15 em 1 min, 30 em 5 min e 600 em 6 h. Quem passa disso fica bloqueado por um tempo (30 min no limite de 5 min), então o plugin para antes e avisa quanto falta. Outros programas de preço na mesma rede gastam o mesmo limite.

O site conta dano e defesas como seriam com 20% de qualidade, e a busca faz o mesmo ("Q20" na janela).

## Viagem ao vendedor

Com "Viajar com um clique" ligado, um clique em um anúncio de compra instantânea faz o mesmo que o botão "Travel to Hideout" do site. Lá, você mesmo compra o item. O jogo precisa estar aberto, com seu personagem logado.

- Precisa do seu login no site de trade, o cookie `POESESSID`, que dá acesso à sua conta lá. Ele fica criptografado para o seu usuário do Windows, vai só para pathofexile.com e só quando você clica em um anúncio. **Apagar o login** o remove. Nunca passe esse valor a ninguém.
- Um clique envia um pedido de viagem; nada se repete sozinho.
- **Risco**: a Grinding Gear Games não documenta essa parte do site, e as regras dela não permitem que ferramentas a usem sem autorização. Por isso vem desligado. Use por sua conta e risco.

## Atualização e reparo

O plugin mantém os dados dos itens certos sozinho:

- Duas vezes por dia, busca as listas de mods, itens e moedas do próprio site de trade, então as novidades de um patch funcionam no primeiro dia, e as tabelas deste repositório, refeitas todo dia por um workflow. Dá para desligar nas configurações.
- Os downloads são conferidos antes do uso e a cada início. Um arquivo danificado é apagado e trocado; até lá valem as tabelas que vieram com o plugin.
- Se o site não conhece uma parte da busca, o plugin tira essa parte, busca de novo e procura dados novos.
- Uma liga que acabou dá lugar à atual, um pedido que falhou é repetido e um arquivo de configurações danificado é posto de lado.
- **Reparar**, nas configurações, apaga tudo o que foi baixado e baixa de novo. As configurações também avisam quando há versão nova do plugin.

## Compilar

Com o Visual Studio 2022 (ou Build Tools) e as ferramentas de C++:

```
msbuild PriceCheck.sln -p:Configuration=Release -p:Platform=x64
```

O resultado fica em `x64\Release\Plugins\PriceCheck`. O GitHub Actions faz o mesmo a cada push. Uma tag `vX.Y.Z`, igual à versão em `PriceCheck.cpp`, publica a release com as notas de `RELEASE_NOTES.md`.

| Comando | Para quê |
|---|---|
| `tests\run.cmd` | Testes, sem internet. Com `--live`, também usa o site de trade, o poe.ninja e o servidor de imagens. |
| `tests\preview.cmd` | Compila um programa que desenha a janela em imagens, sem o jogo. |
| `python tools/build_data.py` | Atualiza `data/` com os dados do Exiled Exchange 2 (o workflow `data` faz isso todo dia). |
| `python tools/plugin_i18n/gen.py Plugins/PriceCheck` | Refaz o cabeçalho de textos depois de mudar `lang/en.json`. |

Este projeto não é afiliado à Grinding Gear Games.

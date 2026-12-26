# Price Check

[English](README.md) | **Português**

Plugin de preços para Path of Exile 2: aperte **Alt+E** com o cursor sobre um item e veja quanto ele vale numa janela sobre o jogo, sem outro programa aberto.

- **Equipamentos, joias e mapas**: busca no site de trade pelo que o item dá e mostra os anúncios mais baratos, com uma estimativa (a mediana dos 10 primeiros). Pare o cursor sobre um anúncio para ver o item.
- **Totais**: resistência elemental, vida, mana, escudo de energia e atributos são buscados somados, como os compradores fazem.
- **Moedas, gemas e únicos**: mostra o preço que o programa que carrega o plugin conhece, o do poe.ninja e os últimos 7 dias. Para moedas, mostra também o que os vendedores oferecem agora; para únicos, os anúncios.
- **Únicos não identificados**: reconhecidos pela arte quando o item está no inventário ou no baú aberto. Nos outros casos, a janela mostra quais únicos a base pode ser, com imagens e preços.
- **O cartão do item é a busca**: clique numa linha para incluí-la ou tirá-la da busca e clique no mínimo ou no máximo ao lado para digitar um número, ou arraste. Tiers, prefixos, sufixos e rolagens aparecem à esquerda. Os mods ocultos (runas, o que um total já soma, nível exigido) ficam a um clique, ou sempre visíveis se você ligar isso nas configurações.
- **Templates**: ampla (-10%), base para craft, preço rápido e busca exata. As configurações definem com qual delas os itens únicos, raros, mágicos e normais abrem, e a margem.
- Um clique num anúncio abre os anúncios daquele vendedor no site de trade.
- A janela abre no meio da tela, ao lado do cursor ou nas coordenadas que você escolher. Dá para travá-la ali, para que o mouse não a arraste.
- Também entram na busca, com um clique: prefixos e sufixos vazios, o que a waystone dá, fraturado, santificado, espelhado e corrompido duas vezes.
- Imagens do item e das moedas, do servidor de imagens do próprio jogo.
- Filtre os anúncios por moeda, tipo de venda e data, ou abra a mesma busca no site.
- O X ou um clique fora fecha a janela. Ela também fecha quando o programa que carrega o plugin assume o mouse. O plugin nunca captura o Esc, então o que outros programas fazem com ele continua funcionando.

O jogo pode estar em inglês, português (Brasil), russo, espanhol, coreano, alemão, francês, japonês ou tailandês: o plugin reconhece a língua pelo próprio item, sem nada para configurar. A busca é a mesma em todas, e os anúncios aparecem em inglês. A janela existe nessas mesmas línguas e segue a do programa que carrega o plugin. Chinês não é suportado.

## Como funciona

O atalho só existe enquanto o jogo está em primeiro plano. O plugin manda o comando de copiar do próprio jogo (Ctrl+Alt+C), lê o texto do item e devolve o que estava na sua área de transferência. Enquanto você digita um número na janela, as teclas numéricas vão para ela e não para o jogo. Quando você solta o atalho, ele avisa de novo ao jogo que o Alt foi solto, porque o jogo mantém o tooltip do item na tela enquanto acha que o Alt está pressionado.

A busca usa a API do site oficial, pathofexile2.com, sem login: o plugin nunca pede um. Os nomes das ligas vêm do poe.ninja. O site limita as buscas por endereço de internet: 5 em 10 s, 15 em 1 min, 30 em 5 min e 600 em 6 h. Quem passa disso fica bloqueado por um tempo (30 min no limite de 5 min), então o plugin se segura bem antes e avisa por quanto tempo: envia no máximo 300 buscas em 6 h, 18 em 5 min, 9 em 1 min e 3 em 10 s, e menos seguidas depois da metade das 300. Assim sobra espaço para outros programas no mesmo endereço. Quando eles deixam a contagem do site perto de um limite, o plugin envia uma busca a cada 12 min ou mais até haver espaço de novo. Depois que o site recusa um pedido (403), ele não envia nada por 5 min. "Buscar na hora" vem desligado: a janela abre com o item e busca quando você clica em **Buscar**.

O site conta dano e defesas como seriam com 20% de qualidade, e a busca faz o mesmo ("Q20" na janela).

## Atualização e reparo

O plugin mantém os dados dos itens certos sozinho:

- Duas vezes por dia, busca as listas de mods, itens e moedas do próprio site de trade, então as novidades de um patch funcionam no primeiro dia. Dá para desligar nas configurações. O resto dos dados dos itens vem em cada versão do plugin; nada é baixado deste repositório.
- Os downloads são conferidos antes do uso e a cada início. Um arquivo danificado é apagado e trocado; até lá valem os dados que vieram com o plugin.
- Se o site não conhece uma parte da busca, o plugin tira essa parte, busca de novo e procura dados novos.
- Uma liga que acabou dá lugar à atual, um pedido que falhou é repetido e um arquivo de configurações danificado é posto de lado.
- **Reparar**, nas configurações, apaga tudo o que foi baixado e baixa de novo.

## Compilar

Só é preciso para mudar o plugin: as [releases](https://github.com/cleo-dev/PriceCheck/releases) já o trazem pronto.

### O que instalar

Windows 10 ou 11 (64 bits) e um destes, os dois gratuitos:

- [Visual Studio 2022](https://visualstudio.microsoft.com/vs/older-downloads/) (a edição Community basta), ou
- só as ferramentas de compilação, sem o editor: "Ferramentas de Build do Visual Studio 2022", na mesma página.

No instalador, marque **Desenvolvimento para desktop com C++** e deixe as opções padrão dela. Não precisa de mais nada para compilar. O Python 3 é só para os scripts de `tools/`.

### Passo a passo

1. Pegue o código: `git clone https://github.com/cleo-dev/PriceCheck.git`, ou **Code > Download ZIP** no GitHub e extraia.
2. Compile, de um destes jeitos:
   - **No Visual Studio**: abra `PriceCheck.sln`, escolha **Release** e **x64** no topo e use **Compilação > Compilar Solução**.
   - **No terminal**: abra o **Developer Command Prompt for VS 2022** pelo menu Iniciar (um terminal comum normalmente não encontra o `msbuild`), entre na pasta e rode:

     ```
     cd C:\caminho\do\PriceCheck
     msbuild PriceCheck.sln -p:Configuration=Release -p:Platform=x64
     ```
3. O plugin fica em `x64\Release\Plugins\PriceCheck`. A `PriceCheck.dll` precisa das pastas `lang` e `data` ao lado dela: copie as três juntas. Os outros arquivos dali não são necessários.

### Sem instalar nada

O GitHub pode compilar para você:

1. Faça um **fork** deste repositório. No seu fork, abra **Actions** e ative os workflows.
2. Escolha **build > Run workflow**. Cada push na `main` também o inicia.
3. Quando terminar, abra a execução e baixe **PriceCheck** em **Artifacts**: um zip com a DLL e as pastas dela.

### Erros comuns

| Mensagem | O que fazer |
|---|---|
| `'msbuild' não é reconhecido` | Use o Developer Command Prompt for VS 2022, não um terminal comum. |
| `MSB8020`: as ferramentas de build v143 não foram encontradas | No instalador, adicione "MSVC v143 - Ferramentas de build do VS 2022 C++ x64/x86". Um Visual Studio mais novo também precisa delas. |
| `MSB8036`: o SDK do Windows não foi encontrado | No instalador, adicione um SDK do Windows 10 ou 11. |
| `LNK1104`: não é possível abrir `PriceCheck.dll` | Um programa está usando a DLL. Feche-o e compile de novo. |
| A janela aparece sem textos, ou o plugin não encontra os dados dos itens | As pastas `lang` e `data` não estão ao lado da DLL. |

### Testes e ferramentas

O GitHub Actions compila e testa cada push. Uma tag `vX.Y.Z`, igual à versão em `PriceCheck.cpp`, publica a release com as notas de `RELEASE_NOTES.md`. Os comandos abaixo rodam em qualquer terminal, na pasta do projeto; os dois `.cmd` encontram o compilador sozinhos.

| Comando | Para quê |
|---|---|
| `tests\run.cmd` | Testes, sem internet. Com `--live`, também usa o site de trade, o poe.ninja e o servidor de imagens; `--live-data` faz o mesmo sem buscas. |
| `tests\preview.cmd` | Compila um programa que desenha a janela em imagens, sem o jogo. |
| `python tools/build_data.py` | Atualiza `data/` com os dados do Exiled Exchange 2 (o workflow `data` faz isso todo dia, para a versão seguinte). |
| `python tools/plugin_i18n/gen.py Plugins/PriceCheck` | Refaz o cabeçalho de textos depois de mudar `lang/en.json`. Com `--gate`, confere se todas as línguas têm todos os textos, como o GitHub faz. |

## Licença

[MIT](LICENSE). Os arquivos de `POEFixer/plugin_sdk` e `POEFixer/core` são do autor deles e estão aqui só para compilar o plugin. O trabalho de terceiros usado no plugin está em [THIRD_PARTY_NOTICES.txt](Plugins/PriceCheck/data/THIRD_PARTY_NOTICES.txt).

Este projeto não é afiliado à Grinding Gear Games.
